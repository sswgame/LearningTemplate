/**
 * @file TickStageGraph.cpp
 * @brief 선행 조건 스테이지 그래프 구현입니다(후보 모으기 · 선행 조건 그래프 · 레벨과 칸 나누기, 말단 오브젝트의 대기 편집, 스테이지 일괄 목록).
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/TickStageGraph.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Foundation/Reflection/TypeInfo.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct TickStageGraphInternal
        {
            /** @brief 물리 뒤 단계의 첫 그룹입니다. 같은 단계의 그룹끼리는 그 사이에 틱 결과 적용이 없습니다. */
            static constexpr uint8 kPostPhysicsGroup = static_cast<uint8>( TickGroup::PostPhysics );

            /** @brief 선행 조건 스테이지를 지을 때의 후보 하나입니다(선행 조건을 가진 항목 + 그 선행 목록). */
            struct StageCandidate
            {
                TickStageItem                      _stageItem;                 ///< 스테이지에 들 항목과 자리 키
                uint32                             _objectOrdinal{ 0 };        ///< 후보를 낸 오브젝트의 순번(0 부터, 후보가 있는 오브젝트만)
                const vector<SubTickPrerequisite>* _pPrerequisites{ nullptr }; ///< 항목(주 틱 · 서브틱)의 선행 목록
                optional<uint8>                    _externalGroup;             ///< 보통 길에서 도는 선행 조건 중 가장 늦은 그룹. 없으면 비어 있다.
                optional<uint8>                    _externalWriteGroup;        ///< 그중 쓰기를 보는(`ReadsWrites`) 선행 조건의 가장 늦은 그룹 — 적용을 먼저 할지 가른다
            };

            /** @brief 그룹의 단계 첫 그룹입니다(물리 앞이면 0, 뒤면 PostPhysics). */
            static uint8 getPhaseFirstGroup( uint8 group ) { return group >= kPostPhysicsGroup ? kPostPhysicsGroup : 0; }

            /**
             * @brief 스테이지 안의 순서 규칙의 유일한 정의입니다(`TickStageItem` — 순서 키, 타입 · 서브틱, 오브젝트 id). @p left 가 @p right 보다 엄격하게 앞이면 true 입니다.
             * @details 전체 재구축의 정렬과 증분 끼움(`insertIntoStage`)이 이 함수만 쓰므로 두 길의 순서가 어긋날 수 없다.
             */
            static bool isOrderedBefore( const TickStageItem& left, const TickStageItem& right )
            {
                if ( left._item._orderKey != right._item._orderKey )
                    return left._item._orderKey < right._item._orderKey;
                if ( left._typeSortKey != right._typeSortKey )
                    return left._typeSortKey < right._typeSortKey;
                return left._objectID < right._objectID;
            }

            /** @brief 항목(주 틱 · 서브틱)의 선행 목록을 찾습니다. 없으면 nullptr. */
            static const vector<SubTickPrerequisite>* findPrerequisiteList( const TickItem& item )
            {
                if ( item._pComponent == nullptr )
                    return nullptr;
                return ReflectAccess<ComponentTickAccessTag>::findTickPrerequisites( *item._pComponent, item._subTickID );
            }

            /**
             * @brief 오브젝트 항목이 스테이지에 들면(선행 조건을 가진 살아 있는 컴포넌트) 그 후보를 냅니다. 아니면 비어 있습니다.
             * @param bTypeOrder 자리 키에 타입 · 서브틱을 넣을지(일괄 경로). 꺼진 기준 길은 0 이다(`TickStageItem`)
             */
            static optional<StageCandidate> makeCandidate( const TickItem& item, uint64 objectID, bool bTypeOrder )
            {
                const bool bSkipItem = item._bHasPrerequisite == SW_FALSE || item._pComponent == nullptr || item._pComponent->isPendingDestroy();
                if ( bSkipItem )
                    return nullopt;
                StageCandidate candidate{};
                candidate._pPrerequisites = findPrerequisiteList( item );
                if ( candidate._pPrerequisites == nullptr )
                    return nullopt;
                candidate._stageItem._item     = item;
                candidate._stageItem._objectID = objectID;
                if ( bTypeOrder )
                {
                    const TypeInfo* pType             = item._pComponent->getCachedTypeInfo();
                    const uint64    typeID            = pType != nullptr ? pType->_typeID : 0u;
                    candidate._stageItem._typeSortKey = ( typeID << 32 ) | item._subTickID;
                }
                return candidate;
            }

            /**
             * @brief 보통 길에서 도는 선행 조건 항목의 그룹을 찾습니다. 오브젝트가 없거나 꺼졌거나 그 항목이 없으면 비어 있습니다.
             * @details 핸들이 든 오브젝트 id 로 찾고 그 오브젝트의 항목만 훑습니다(씬 전체를 보지 않는다).
             */
            static optional<uint8> findExternalGroup( GameObjectManager& manager, const SubTickHandle& handle )
            {
                GameObject* pObject         = manager.findGameObjectByID( handle._objectID );
                const bool  bInactiveObject = pObject == nullptr || pObject->isPendingDestroy() || pObject->isActiveInHierarchy() == false;
                if ( bInactiveObject )
                    return nullopt;
                for ( const TickItem& item : ReflectAccess<GameObjectTickAccessTag>::getTickItems( *pObject ) )
                {
                    const bool bMatchingTickItem = item._pComponent != nullptr && item._pComponent->getComponentID() == handle._componentID && item._subTickID == handle._subTickID &&
                                                   item._pComponent->isPendingDestroy() == false;
                    if ( bMatchingTickItem )
                        return item._group;
                }
                return nullopt;
            }

            /** @brief 후보를 (구성요소 id, 서브틱 id) 로 찾는 표입니다. 한 번 짓고 그래프와 바깥 선행 조건 검사가 함께 씁니다. */
            struct CandidateIndex
            {
                unordered_map<SubTickHandle, uint32> _indexMap;

                void rebuild( const vector<StageCandidate>& candidates )
                {
                    _indexMap.clear();
                    _indexMap.reserve( candidates.size() );
                    for ( uint32 index = 0; index < candidates.size(); ++index )
                    {
                        const TickItem& item = candidates[index]._stageItem._item;
                        _indexMap.emplace( SubTickHandle{ item._pComponent->getComponentID(), item._subTickID }, index );
                    }
                }

                /** @brief 후보 번호를 돌려줍니다. 없으면 비어 있습니다. */
                optional<uint32> find( uint64 componentID, uint32 subTickID ) const
                {
                    const auto it = _indexMap.find( SubTickHandle{ componentID, subTickID } );
                    if ( it == _indexMap.end() )
                        return nullopt;
                    return it->second;
                }
            };

            /** @brief 후보 사이의 선행 조건 그래프입니다(CSR). `_targets[_offsets[i] .. _offsets[i + 1])` 이 후보 i 를 기다리는 후보들입니다. */
            struct PrerequisiteGraph
            {
                vector<uint32> _offsets;
                vector<uint32> _targets;
                vector<uint8>  _readsWrites; ///< 간선마다(`_targets` 과 같은 자리) 쓰기를 보는 간선(`TickPrerequisiteType::ReadsWrites`)이면 1 — 레벨을 하나 올린다
            };

            /** @brief 선행 목록 원소 하나를 보통 길 그룹 칸들에 접습니다(가장 늦은 그룹, 쓰기를 보는 간선이면 쓰기 그룹도). */
            static void foldExternalGroup( optional<uint8>& inoutGroup, optional<uint8>& inoutWriteGroup, const optional<uint8>& externalGroup, TickPrerequisiteType type )
            {
                if ( externalGroup.has_value() == false )
                    return;
                if ( inoutGroup.has_value() == false || *inoutGroup < *externalGroup )
                    inoutGroup = externalGroup;
                const bool bLaterWrite = type == TickPrerequisiteType::ReadsWrites && ( inoutWriteGroup.has_value() == false || *inoutWriteGroup < *externalGroup );
                if ( bLaterWrite )
                    inoutWriteGroup = externalGroup;
            }

            /** @brief 순환에 든 항목이 모이는 스테이지의 레벨입니다(어느 정상 레벨보다 뒤이고, 오류 로그와 함께 마지막에 돈다). */
            static constexpr uint32 kCycleLevel = constant::invalid_index::kUint32;

            /**
             * @brief 후보들 사이의 선행 조건 그래프를 짓습니다. 후보에 없는 선행 조건은 여기서 보지 않습니다(보통 길 — `findExternalGroup`).
             * @details 찾을 수 없는 선행 조건과 자기 자신은 순서를 만들지 않습니다. 간선을 한 번 모아 세어 나누는 정렬로 CSR 을 만듭니다(후보마다 벡터 할당 없음).
             */
            static void populatePrerequisiteGraph( const vector<StageCandidate>& candidates, const CandidateIndex& index, PrerequisiteGraph& outGraph )
            {
                const size_t count = candidates.size();
                outGraph._offsets.assign( count + 1, 0 );
                vector<uint64> edges;       // (선행 후보 << 32) | 기다리는 후보
                vector<uint8>  readsWrites; // edges 와 같은 자리의 간선 종류
                for ( uint32 dependent = 0; dependent < count; ++dependent )
                {
                    for ( const SubTickPrerequisite& prerequisite : *candidates[dependent]._pPrerequisites )
                    {
                        const optional<uint32> foundSource = index.find( prerequisite._handle._componentID, prerequisite._handle._subTickID );
                        if ( foundSource.has_value() == false || *foundSource == dependent )
                            continue;
                        const uint32 source = *foundSource;
                        edges.push_back( ( static_cast<uint64>( source ) << 32 ) | dependent );
                        readsWrites.push_back( prerequisite._type == TickPrerequisiteType::ReadsWrites ? SW_TRUE : SW_FALSE );
                        ++outGraph._offsets[source + 1];
                    }
                }
                for ( size_t node = 0; node < count; ++node )
                {
                    outGraph._offsets[node + 1] += outGraph._offsets[node];
                }
                outGraph._targets.assign( edges.size(), 0 );
                outGraph._readsWrites.assign( edges.size(), SW_FALSE );
                vector<uint32> cursors( outGraph._offsets.begin(), outGraph._offsets.end() - 1 );
                for ( size_t edgeIndex = 0; edgeIndex < edges.size(); ++edgeIndex )
                {
                    const uint32 slot           = cursors[static_cast<uint32>( edges[edgeIndex] >> 32 )]++;
                    outGraph._targets[slot]     = static_cast<uint32>( edges[edgeIndex] );
                    outGraph._readsWrites[slot] = readsWrites[edgeIndex];
                }
            }

            /**
             * @brief 후보 @p members 사이에서 @p isEdge( 기다리는 후보 ) 가 참인 간선만으로 위상 순서를 냅니다(`DependencyGraph::sortInDataOrder`).
             * @details 그래프 번호는 @p members 안 자리이고 @p inoutLocalList(후보 → 자리)에 적어 둔다. 준비된 것 가운데 자리가 앞인 것이 먼저다.
             *          @p isEdge 는 @p members 안의 후보에만 참이어야 한다. 순환이면 `_orders` 는 순환 밖 후보만 담는다.
             */
            template <typename TIsEdge>
            static DependencyOrder sortMembers( const vector<uint32>& members, const PrerequisiteGraph& graph, vector<uint32>& inoutLocalList, const TIsEdge& isEdge )
            {
                const uint32 count = static_cast<uint32>( members.size() );
                for ( uint32 local = 0; local < count; ++local )
                {
                    inoutLocalList[members[local]] = local;
                }
                DependencyGraph dependencyGraph( count );
                for ( uint32 local = 0; local < count; ++local )
                {
                    const uint32 member = members[local];
                    for ( uint32 edge = graph._offsets[member]; edge < graph._offsets[member + 1]; ++edge )
                    {
                        if ( isEdge( graph._targets[edge] ) )
                            dependencyGraph.addDependency( inoutLocalList[graph._targets[edge]], local );
                    }
                }
                return dependencyGraph.sortInDataOrder();
            }

            /** @brief 보통 길의 선행 조건이 뒤 그룹이면 후보를 그 그룹으로 올립니다. */
            static void raiseToExternalGroup( StageCandidate& candidate )
            {
                uint8& group = candidate._stageItem._item._group;
                if ( candidate._externalGroup.has_value() && group < *candidate._externalGroup )
                    group = *candidate._externalGroup;
            }

            /**
             * @brief 선행 조건이 뒤 그룹에 있는 후보를 그 그룹으로 옮깁니다. 사슬을 따라 옮깁니다(언리얼 `QueueTickFunction` 의 `ActualStartTickGroup`).
             * @details 보통 길의 선행 조건은 그 그룹(`_externalGroup`)으로 먼저 올리고, 후보 사이의 간선은 위상 순서(Kahn)로 걸으며 "내 그룹 =
             *          max(내 그룹, 선행의 그룹)" 을 적습니다. 앞 그룹의 선행 조건은 이미 끝났으므로 아무것도 바꾸지 않습니다. 순환에 걸린 후보(와 그
             *          뒤)는 위상 순서가 없으니 제 그룹에 둡니다(순환은 그룹 안에서 순서 키로 방어합니다).
             */
            static void raiseGroupsToPrerequisites( vector<StageCandidate>& candidates, const PrerequisiteGraph& graph )
            {
                const size_t count = candidates.size();
                for ( StageCandidate& candidate : candidates )
                {
                    raiseToExternalGroup( candidate );
                }

                vector<uint32> allList( count, 0 ); // 모든 후보라 그래프 번호가 곧 후보 번호다
                for ( uint32 index = 0; index < count; ++index )
                {
                    allList[index] = index;
                }
                vector<uint32>        localList( count, 0 );
                const DependencyOrder order = sortMembers( allList, graph, localList, []( uint32 )
                { return true; } );
                for ( const uint32 current : order._orders )
                {
                    const uint8 group = candidates[current]._stageItem._item._group;
                    for ( uint32 edge = graph._offsets[current]; edge < graph._offsets[current + 1]; ++edge )
                    {
                        uint8& nextGroup = candidates[graph._targets[edge]]._stageItem._item._group;
                        nextGroup        = MathUtil::max( group, nextGroup );
                    }
                }
            }

            /**
             * @brief 칸을 고를 때의 순서(순서 키, 후보 번호)로 정렬합니다. 후보 번호는 (오브젝트 id, 오브젝트 안 항목 순) 순이라 한 오브젝트의 같은 순서 키 항목은
             *        컴포넌트 · 등록 순서대로 앞 칸부터 든다(`TickRegistry::refreshObject` 의 항목 순서 — 증분 끼움 `applyStageDelta` 와 같다).
             */
            static void sortForSlots( const vector<StageCandidate>& candidates, vector<uint32>& levels )
            {
                VectorUtil::sort( levels, [&candidates]( uint32 left, uint32 right )
                {
                    const uint8 leftKey  = candidates[left]._stageItem._item._orderKey;
                    const uint8 rightKey = candidates[right]._stageItem._item._orderKey;
                    return leftKey != rightKey ? leftKey < rightKey : left < right;
                } );
            }

            /** @brief 한 칸(스테이지)의 후보를 자리 키 순으로 정렬합니다. 한 칸에 한 오브젝트의 항목은 하나라 자리 키가 겹치지 않는다. */
            static void sortStageMembers( const vector<StageCandidate>& candidates, vector<uint32>& members )
            {
                VectorUtil::sort( members, [&candidates]( uint32 left, uint32 right )
                { return isOrderedBefore( candidates[left]._stageItem, candidates[right]._stageItem ); } );
            }

            /** @brief 보통 길의 쓰기를 보는 선행 조건이 이 단계(같은 단계의 이 그룹 또는 앞 그룹)에서 돌았으면 그 쓰기를 먼저 적용해야 한다. 순서만 간선은 적용을 기다리지 않는다. */
            static bool isWaitingOnObjectPath( const vector<StageCandidate>& candidates, const vector<uint32>& levels )
            {
                for ( const uint32 index : levels )
                {
                    const StageCandidate& candidate = candidates[index];
                    if ( candidate._externalWriteGroup.has_value() && *candidate._externalWriteGroup >= getPhaseFirstGroup( candidate._stageItem._item._group ) )
                        return true;
                }
                return false;
            }

            /**
             * @brief 선행 조건 스테이지를 짓는 일과 그 작업 칸입니다(후보 수만큼 한 번 잡고 그룹 · 레벨마다 되씁니다). 칸은 이 타입의 짓기 함수만 만진다.
             */
            class StageBuilder
            {
            public:
                /** @brief 후보 @p candidateCount 개 · 후보를 낸 오브젝트 @p objectCount 개만큼 작업 칸을 잡습니다. */
                StageBuilder( size_t candidateCount, uint32 objectCount )
                    : _visitedList{}
                    , _levels{}
                    , _localList{}
                    , _minSlots{}
                    , _assignedSlots{}
                    , _positions{}
                    , _slots{}
                {
                    _visitedList.resize( candidateCount, 0 );
                    _levels.resize( candidateCount, 0 );
                    _localList.resize( candidateCount, 0 );
                    _minSlots.resize( candidateCount, 0 );
                    _assignedSlots.resize( candidateCount, 0 );
                    _positions.resize( candidateCount, 0 );
                    _slots.resize( objectCount, 0 );
                }

                /**
                 * @brief 한 그룹의 후보(@p groupMembers — 후보 번호)를 선행 조건 순서로 갈라 스테이지를 붙입니다(쓰기 간선 레벨 + 레벨마다 칸 스테이지 · 순서만 태스크 간선).
                 * @details 위상 순서(Kahn)로 걸으며 레벨 = max(선행 레벨 + 쓰기를 보는 간선이면 1) 을 매긴다. 레벨 0 은 쓰기를 기다리는 후보 사이 간선이 없지만, 보통 길의
                 *          쓰기를 보는 선행 조건이 같은 단계에서 돌았으면(그 쓰기가 아직 대기 중이다) 그 레벨도 돌기 전에 적용한다. 레벨 1 부터는 늘 앞 레벨의 쓰기를
                 *          기다린다. 다른 그룹에 있는 후보와의 간선은 그룹 사이 장벽이 지키므로 세지 않는다.
                 */
                void appendGroupStages( const vector<StageCandidate>& candidates, const vector<uint32>& groupMembers, const PrerequisiteGraph& graph, uint8 group,
                                        vector<TickStage>& outStages )
                {
                    const size_t count = groupMembers.size();
                    if ( count == 0 )
                        return;

                    for ( const uint32 member : groupMembers )
                    {
                        _visitedList[member] = 0;
                        _levels[member]      = 0;
                    }
                    const DependencyOrder groupOrder = sortMembers( groupMembers, graph, _localList, [&candidates, group]( uint32 target )
                    { return candidates[target]._stageItem._item._group == group; } );

                    vector<uint32> orders;
                    orders.reserve( groupOrder._orders.size() );
                    uint32 maxLevel = 0;
                    for ( const uint32 local : groupOrder._orders )
                    {
                        const uint32 current  = groupMembers[local];
                        _visitedList[current] = 1;
                        maxLevel              = MathUtil::max( maxLevel, _levels[current] );
                        orders.push_back( current );
                        for ( uint32 edge = graph._offsets[current]; edge < graph._offsets[current + 1]; ++edge )
                        {
                            const uint32 next = graph._targets[edge];
                            if ( candidates[next]._stageItem._item._group == group )
                                _levels[next] = MathUtil::max( _levels[next], _levels[current] + graph._readsWrites[edge] );
                        }
                    }

                    // 레벨마다 칸 스테이지. 레벨 수는 쓰기 간선 사슬의 깊이라 후보 수까지 닿는다. 레벨마다 위상 순서를 다시 훑으면 O(레벨 · 후보)라,
                    // 레벨로 한 번 세어 나눈다(안정 — 레벨 안은 위상 순서 그대로다).
                    if ( orders.empty() == false )
                    {
                        vector<uint32> levelOffsets( static_cast<size_t>( maxLevel ) + 2, 0 );
                        for ( const uint32 member : orders )
                        {
                            ++levelOffsets[_levels[member] + 1];
                        }
                        for ( uint32 level = 0; level <= maxLevel; ++level )
                        {
                            levelOffsets[level + 1] += levelOffsets[level];
                        }
                        vector<uint32> byLevelList( orders.size(), 0 );
                        vector<uint32> cursors( levelOffsets.begin(), levelOffsets.end() - 1 );
                        for ( const uint32 member : orders )
                        {
                            byLevelList[cursors[_levels[member]]++] = member;
                        }
                        vector<uint32> levels;
                        for ( uint32 level = 0; level <= maxLevel; ++level )
                        {
                            if ( levelOffsets[level] == levelOffsets[level + 1] )
                                continue;
                            levels.clear();
                            for ( uint32 position = levelOffsets[level]; position < levelOffsets[level + 1]; ++position )
                            {
                                levels.push_back( byLevelList[position] );
                            }
                            appendLevelStages( candidates, levels, graph, group, level, level > 0 || isWaitingOnObjectPath( candidates, levels ), outStages );
                        }
                    }

                    // 순환 방어: 닿지 못한 것은 순서 키 순으로 마지막에 붙인다. 틱이 조용히 빠지는 것보다 낫다. 순환은 선행 조건을 잘못 건 데이터 결함이므로
                    // 오류로 알린다(스테이지는 선행 조건이 바뀔 때만 다시 만들어서 프레임마다 쏟아지지 않는다).
                    if ( orders.size() < count )
                    {
                        SW_LOG_ERROR_ID( "TickRegistry.SubTickPrerequisitesForm", "Sub-tick prerequisites form a cycle: %# sub-ticks cannot be ordered and run last in their group by order key - break the cycle",
                                         static_cast<uint32>( count - orders.size() ) );
                        vector<uint32> remainingList;
                        for ( const uint32 member : groupMembers )
                        {
                            if ( _visitedList[member] == 0 )
                                remainingList.push_back( member );
                        }
                        // 위상 순서에 들지 않은 후보끼리는 레벨 간선이 없어 오브젝트별 칸 나누기만 남는다.
                        appendLevelStages( candidates, remainingList, graph, group, kCycleLevel, true, outStages );
                    }
                }

            private:
                /**
                 * @brief 한 레벨(@p levels — 같은 그룹 · 같은 레벨의 후보)을 오브젝트별 칸 스테이지로 붙이고, 같은 칸의 순서만 간선을 스테이지 간선으로 적습니다.
                 * @details 레벨 안 간선은 모두 순서만이다(쓰기를 보는 간선은 레벨을 올린다). (순서 키, 후보 번호) 순위가 작은 것부터 위상 순(`DependencyGraph::sortInDataOrder`)으로 걸으며 칸을 고른다 —
                 *          칸 = max(그 오브젝트의 다음 칸, 순서만 선행이 든 칸). 그래서 같은 오브젝트는 칸이 갈리고(한 스테이지에 하나), 간선의 뒤쪽은 앞쪽과 같은 칸
                 *          (스테이지 간선 → 태스크 간선)이거나 뒤 칸(장벽)이다. 간선이 없으면 (순서 키, 항목 순)대로 오브젝트마다 0 번 칸부터 찬다.
                 *          칸 안의 항목은 자리 키 순(`isOrderedBefore`)으로 놓는다 — 일괄 목록이 같은 타입 · 서브틱 이웃을 묶는다.
                 *          @p bWaits 면 첫 칸에만 "돌기 전에 적용" 을 세운다. 같은 레벨은 서로 기다리지 않으니 둘째 칸부터는 이미 적용된 값을 본다.
                 */
                void appendLevelStages( const vector<StageCandidate>& candidates, vector<uint32>& levels, const PrerequisiteGraph& graph, uint8 group, uint32 level,
                                        bool bWaits, vector<TickStage>& outStages )
                {
                    sortForSlots( candidates, levels );
                    for ( const uint32 member : levels )
                    {
                        _minSlots[member]      = 0;
                        _assignedSlots[member] = 0;
                    }
                    const auto isLevelEdge = [this, &candidates, group, level]( uint32 target )
                    { return candidates[target]._stageItem._item._group == group && _visitedList[target] != 0 && _levels[target] == level; };
                    // 그래프 번호가 (순서 키, 후보 번호) 순위라 "준비된 것 가운데 번호가 작은 것 먼저" 가 순위 순이다. 레벨 안은 위상 순서에 든 후보뿐이라 순환이 없다.
                    const DependencyOrder levelOrder = sortMembers( levels, graph, _localList, isLevelEdge );
                    SW_ASSERT( levelOrder.isSorted() );
                    vector<vector<uint32>> slotMembers;
                    for ( const uint32 rank : levelOrder._orders )
                    {
                        const uint32 current    = levels[rank];
                        uint32&      nextSlot   = _slots[candidates[current]._objectOrdinal];
                        const uint32 slot       = MathUtil::max( nextSlot, _minSlots[current] );
                        nextSlot                = slot + 1;
                        _assignedSlots[current] = slot;
                        if ( slot == slotMembers.size() )
                            slotMembers.emplace_back();
                        slotMembers[slot].push_back( current );
                        for ( uint32 edge = graph._offsets[current]; edge < graph._offsets[current + 1]; ++edge )
                        {
                            const uint32 next = graph._targets[edge];
                            if ( isLevelEdge( next ) )
                                _minSlots[next] = MathUtil::max( _minSlots[next], slot );
                        }
                    }

                    for ( uint32 slot = 0; slot < slotMembers.size(); ++slot )
                    {
                        vector<uint32>& members = slotMembers[slot];
                        sortStageMembers( candidates, members );
                        TickStage& stage    = outStages.emplace_back();
                        stage._group        = group;
                        stage._level        = level;
                        stage._bApplyBefore = ( bWaits && slot == 0 ) ? SW_TRUE : SW_FALSE;
                        for ( uint32 position = 0; position < members.size(); ++position )
                        {
                            const StageCandidate& candidate = candidates[members[position]];
                            _positions[members[position]]   = position;
                            stage._items.push_back( candidate._stageItem );
                        }
                        for ( const uint32 member : members )
                        {
                            for ( uint32 edge = graph._offsets[member]; edge < graph._offsets[member + 1]; ++edge )
                            {
                                const uint32 next = graph._targets[edge];
                                if ( isLevelEdge( next ) && _assignedSlots[next] == slot )
                                    stage._edges.push_back( TickStageEdge{ _positions[member], _positions[next] } );
                            }
                        }
                    }
                    for ( const uint32 member : levels )
                    {
                        _slots[candidates[member]._objectOrdinal] = 0;
                    }
                }

            private:
                vector<uint8>  _visitedList;   ///< 위상 순서에 든 후보
                vector<uint32> _levels;        ///< 후보의 레벨 — 쓰기를 보는 간선만 하나 올린다
                vector<uint32> _localList;     ///< 후보의 그래프 번호(`sortMembers` — 그룹 정렬에서는 그룹 안 자리, 레벨 정렬에서는 순서 키 순위)
                vector<uint32> _minSlots;      ///< 같은 레벨 순서만 선행이 든 칸 중 가장 뒤 — 이보다 앞 칸에 들지 않는다
                vector<uint32> _assignedSlots; ///< 후보가 든 레벨 안 칸
                vector<uint32> _positions;     ///< 후보의 스테이지 안 자리(간선을 항목 번호로 바꿀 때)
                vector<uint32> _slots;         ///< 오브젝트 순번마다 이미 든 스테이지 수(레벨 칸 고르기)
            };

            /**
             * @brief 그룹 @p group 의 레벨 0 에서 @p slot 번째 스테이지의 자리를 찾고, 없으면 레벨 0 의 끝(같은 그룹의 더 높은 레벨이나 다음 그룹이 시작하는 자리)에 만듭니다.
             * @return 그 스테이지의 `stages` 안 자리입니다.
             */
            static size_t getOrCreateLevelZeroStage( vector<TickStage>& inoutStages, uint8 group, uint32 slot )
            {
                size_t stageIndex = inoutStages.size();
                size_t insertAt   = inoutStages.size();
                uint32 seen       = 0;
                for ( size_t index = 0; index < inoutStages.size(); ++index )
                {
                    const TickStage& stage       = inoutStages[index];
                    const bool       bLevelZero  = stage._group == group && stage._level == 0;
                    const bool       bPastLevel0 = stage._group > group || ( stage._group == group && stage._level != 0 );
                    if ( bLevelZero )
                    {
                        if ( seen++ == slot )
                        {
                            stageIndex = index;
                            break;
                        }
                    }
                    else if ( bPastLevel0 )
                    {
                        insertAt = index;
                        break;
                    }
                }
                if ( stageIndex == inoutStages.size() )
                {
                    TickStage created{};
                    created._group = group;
                    created._level = 0;
                    stageIndex     = insertAt;
                    inoutStages.insert( inoutStages.begin() + static_cast<ptrdiff_t>( insertAt ), std::move( created ) );
                }
                return stageIndex;
            }

            /** @brief 항목을 스테이지에 끼웁니다. 전체 재구축과 같은 순서 규칙(`isOrderedBefore`)을 쓰고, 같은 키면 뒤에 붙는다. */
            static void insertIntoStage( TickStage& inoutStage, const TickStageItem& stageItem )
            {
                const auto   orderIt = std::upper_bound( inoutStage._items.begin(), inoutStage._items.end(), stageItem, isOrderedBefore );
                const size_t low     = static_cast<size_t>( orderIt - inoutStage._items.begin() );
                inoutStage._items.insert( orderIt, stageItem );
                for ( TickStageEdge& edge : inoutStage._edges ) // 끼운 자리 뒤 항목의 번호가 하나씩 밀렸다
                {
                    edge._source += edge._source >= low ? 1u : 0u;
                    edge._target += edge._target >= low ? 1u : 0u;
                }
            }

            /** @brief 그룹 @p group 레벨 0 의 0 번 스테이지가 바깥 선행 조건을 기다리게 표시합니다(적용을 먼저 한다). */
            static void markApplyBefore( vector<TickStage>& inoutStages, uint8 group )
            {
                for ( TickStage& stage : inoutStages )
                {
                    if ( stage._group == group && stage._level == 0 )
                    {
                        stage._bApplyBefore = SW_TRUE; // 이 그룹 레벨 0 의 0 번 스테이지다
                        break;
                    }
                }
            }
        };
    } // namespace

    TickStageGraph::TickStageGraph()
        : _stageItemCount{ 0 }
        , _stageEditOrder{ 0 }
        , _stageRemovals{}
        , _stageInsertions{}
        , _stageGeneration{ 1 }
        , _builtStageGeneration{ 0 }
        , _dependentObjectIDSet{}
        , _referencedObjectIDSet{}
        , _stages{}
    {
    }

    void TickStageGraph::refreshObject( GameObjectManager& manager, const GameObject& object, bool bTypeOrder )
    {
        const uint64 objectID      = object.getObjectID();
        const bool   bWasDependent = _dependentObjectIDSet.count( objectID ) > 0;
        const bool   bReferenced   = _referencedObjectIDSet.count( objectID ) > 0;
        bool         bDependent    = false; // 항목 목록은 선행 조건을 가진 틱만 `_bHasPrerequisite` 로 표시한다(`TickRegistry::refreshObject`)
        for ( const TickItem& item : object.getTickItems() )
        {
            bDependent = bDependent || item._bHasPrerequisite == SW_TRUE;
        }
        if ( bDependent )
            (void)_dependentObjectIDSet.insert( objectID );
        else
            (void)_dependentObjectIDSet.erase( objectID );
        if ( bReferenced )
        {
            ++_stageGeneration; // 다른 항목이 이 오브젝트의 항목을 기다린다 — 순서가 바뀔 수 있으니 전부 다시 짓는다
        }
        else if ( bWasDependent || bDependent )
        {
            // 아무도 기다리지 않는 오브젝트는 자기 항목만 끼우고 뺀다. 전체 재구축이 이미 서 있으면 그때 함께 지어진다.
            const bool bRebuildPending = _builtStageGeneration != _stageGeneration;
            if ( bRebuildPending || applyStageDelta( manager, object, bTypeOrder ) == false )
                ++_stageGeneration;
            else
                SW_PROFILE_COUNT( "GT.Scene.tick.stageDeltas", 1 ); // 말단 오브젝트의 항목만 끼우거나 뺐다
        }
    }

    void TickStageGraph::unregisterObject( uint64 objectID )
    {
        // 스테이지가 이 오브젝트의 항목을 들고 있거나(선행 조건을 가진 쪽) 이 오브젝트를 기다린다(가리켜진 쪽) — 다음 틱 전에 다시 짓는다.
        const bool bWasDependent = _dependentObjectIDSet.erase( objectID ) > 0;
        if ( _referencedObjectIDSet.count( objectID ) > 0 )
            ++_stageGeneration;
        else if ( bWasDependent && _builtStageGeneration == _stageGeneration )
            queueStageRemoval( objectID ); // 아무도 기다리지 않으니 자기 항목만 뺀다(스폰이 잦은 팔로워가 전체 재구축을 부르지 않게). 다음 `refresh` 가 한 번에 뺀다
    }

    void TickStageGraph::clear()
    {
        _dependentObjectIDSet.clear();
        _referencedObjectIDSet.clear();
        _stages.clear();
        _stageRemovals.clear();
        _stageInsertions.clear();
        _stageItemCount = 0;
        ++_stageGeneration;
    }

    void TickStageGraph::refresh( GameObjectManager& manager, bool bDispatchChanged, bool bTypeOrder, TickTypeDispatchCache& dispatchCache )
    {
        // 선행 조건에 걸린 오브젝트(가진 쪽 · 가리켜진 쪽)가 바뀌었을 때만 스테이지를 다시 짓는다 — 스폰이 잦아도 사슬 밖이면 오르지 않는다.
        // 다시 지으면 쌓인 편집은 버려진다(`rebuildStages`). 아니면 이번 `refresh` 의 편집을 스테이지에 한 번에 적용한다.
        const bool bRebuild      = _builtStageGeneration != _stageGeneration;
        const bool bStageChanged = bDispatchChanged || bRebuild || _stageRemovals.empty() == false || _stageInsertions.empty() == false;
        if ( bRebuild )
            rebuildStages( manager, bTypeOrder );
        else
            flushStageEdits();
        if ( bStageChanged )
            refreshStageBatches( manager.getSceneEngineSubsystems()._pTickBatchRegistry, dispatchCache );
    }

    void TickStageGraph::queueStageRemoval( uint64 objectID )
    {
        StageRemoval removal{};
        removal._objectID = objectID;
        removal._order    = _stageEditOrder++;
        _stageRemovals.push_back( removal );
    }

    void TickStageGraph::flushStageEdits()
    {
        if ( _stageRemovals.empty() && _stageInsertions.empty() )
            return;

        // 오브젝트마다 마지막 제거 요청 하나만 남기고 id 순으로 둔다(스테이지를 훑을 때 이분 탐색한다).
        vector<StageRemoval>& removals = _stageRemovals;
        VectorUtil::sort( removals, []( const StageRemoval& left, const StageRemoval& right )
        {
            if ( left._objectID != right._objectID )
                return left._objectID < right._objectID;
            return left._order < right._order;
        } );
        size_t keptRemoval = 0;
        for ( size_t index = 0; index < removals.size(); ++index )
        {
            const bool bSupersededByLater = index + 1 < removals.size() && removals[index + 1]._objectID == removals[index]._objectID;
            if ( bSupersededByLater == false )
                removals[keptRemoval++] = removals[index];
        }
        removals.erase( removals.begin() + static_cast<ptrdiff_t>( keptRemoval ), removals.end() );
        const auto findRemoval = [&removals]( uint64 objectID )
        {
            return VectorUtil::lowerBoundBy<&StageRemoval::_objectID>( removals, objectID );
        };

        // 제거: 스테이지마다 한 번 훑으며 요청된 오브젝트의 항목을 걷어 낸다. 남은 항목의 순서는 그대로다.
        if ( removals.empty() == false )
        {
            SW_PROFILE_COUNT( "GT.Scene.tick.stageCompacts", 1 ); // 스테이지를 훑어 항목을 걷어 냈다
            vector<uint32> newIndices;                            // 간선이 있는 스테이지의 옛 번호 → 새 번호(빠졌으면 무효)
            for ( TickStage& stage : _stages )
            {
                newIndices.assign( stage._edges.empty() ? 0 : stage._items.size(), TickRegistry::kNotInList );
                size_t keptCount = 0;
                for ( size_t index = 0; index < stage._items.size(); ++index )
                {
                    const uint64 objectID = stage._items[index]._objectID;
                    const auto   position = findRemoval( objectID );
                    const bool   bRemoved = position != removals.end() && position->_objectID == objectID;
                    if ( bRemoved )
                    {
                        --_stageItemCount;
                        continue;
                    }
                    if ( keptCount != index )
                        stage._items[keptCount] = stage._items[index];
                    if ( newIndices.empty() == false )
                        newIndices[index] = static_cast<uint32>( keptCount );
                    ++keptCount;
                }
                stage._items.resize( keptCount );
                if ( newIndices.empty() )
                    continue;
                // 빠진 항목에 닿은 간선은 버린다 — 빠진 쪽이 기다리던 간선이면 기다릴 이가 없고, 빠진 쪽을 기다리던 간선이면 그 순서는 이제 없다.
                size_t keptEdge = 0;
                for ( const TickStageEdge& edge : stage._edges )
                {
                    const uint32 source = newIndices[edge._source];
                    const uint32 target = newIndices[edge._target];
                    if ( source != TickRegistry::kNotInList && target != TickRegistry::kNotInList )
                        stage._edges[keptEdge++] = TickStageEdge{ source, target };
                }
                stage._edges.resize( keptEdge );
            }
        }

        // 끼움: 쌓인 순서대로 넣는다. 뒤에 같은 오브젝트의 제거 요청이 있었으면 그 요청 앞의 끼움은 낡았다. 자리는 전체 재구축과 같은 키(`TickStageItem`)로
        // 고르므로 끼운 순서와 무관하게 같은 타입 · 서브틱의 이웃이 붙는다 — `refreshStageBatches` 가 그 이웃을 한 일괄 목록으로 묶는다.
        for ( const StageInsertion& insertion : _stageInsertions )
        {
            const uint64 objectID    = insertion._stageItem._objectID;
            const auto   position    = findRemoval( objectID );
            const bool   bSuperseded = position != removals.end() && position->_objectID == objectID && position->_order > insertion._order;
            if ( bSuperseded )
                continue;
            const uint8  group      = insertion._stageItem._item._group;
            const size_t stageIndex = TickStageGraphInternal::getOrCreateLevelZeroStage( _stages, group, insertion._slot );
            TickStageGraphInternal::insertIntoStage( _stages[stageIndex], insertion._stageItem );
            ++_stageItemCount;
            if ( insertion._bMarkApplyBefore == SW_TRUE )
                TickStageGraphInternal::markApplyBefore( _stages, group );
        }
        _stageRemovals.clear();
        _stageInsertions.clear();
    }

    bool TickStageGraph::applyStageDelta( GameObjectManager& manager, const GameObject& object, bool bTypeOrder )
    {
        const uint64 objectID = object.getObjectID();
        queueStageRemoval( objectID );
        if ( object.isPendingDestroy() || object.isActiveInHierarchy() == false )
            return true;

        vector<TickStageGraphInternal::StageCandidate> newList;
        for ( const TickItem& item : object.getTickItems() )
        {
            optional<TickStageGraphInternal::StageCandidate> candidate = TickStageGraphInternal::makeCandidate( item, objectID, bTypeOrder );
            if ( candidate.has_value() == false )
                continue;
            for ( const SubTickPrerequisite& prerequisite : *candidate->_pPrerequisites )
            {
                // 선행 조건이 의존 오브젝트(자기 자신 포함)를 가리키면 후보 사이의 간선이 생길 수 있다 — 말단이 아니다.
                if ( _dependentObjectIDSet.count( prerequisite._handle._objectID ) > 0 )
                    return false;
                (void)_referencedObjectIDSet.insert( prerequisite._handle._objectID );
                TickStageGraphInternal::foldExternalGroup( candidate->_externalGroup, candidate->_externalWriteGroup,
                                                           TickStageGraphInternal::findExternalGroup( manager, prerequisite._handle ), prerequisite._type );
            }
            TickStageGraphInternal::raiseToExternalGroup( *candidate );
            newList.push_back( *candidate );
        }
        VectorUtil::sort<SortStability::Stable>( newList, []( const TickStageGraphInternal::StageCandidate& left, const TickStageGraphInternal::StageCandidate& right )
        {
            const TickItem& leftItem  = left._stageItem._item;
            const TickItem& rightItem = right._stageItem._item;
            if ( leftItem._group != rightItem._group )
                return leftItem._group < rightItem._group;
            return leftItem._orderKey < rightItem._orderKey;
        } );

        // 그룹마다 같은 오브젝트의 항목을 레벨 0 의 0 번 스테이지부터 차례로 넣는다(전체 재구축의 `appendLevelStages` 와 같은 규칙). 넣는 일은 `flushStageEdits` 가 한다.
        size_t cursor = 0;
        while ( cursor < newList.size() )
        {
            const uint8 group  = newList[cursor]._stageItem._item._group;
            bool        bWaits = false;
            for ( uint32 slot = 0; cursor < newList.size() && newList[cursor]._stageItem._item._group == group; ++cursor, ++slot )
            {
                const TickStageGraphInternal::StageCandidate& entry = newList[cursor];
                bWaits                                              = bWaits || ( entry._externalWriteGroup.has_value() &&
                                                                                  *entry._externalWriteGroup >= TickStageGraphInternal::getPhaseFirstGroup( group ) );
                const bool     bLastOfGroup                         = cursor + 1 == newList.size() || newList[cursor + 1]._stageItem._item._group != group;
                StageInsertion insertion{};
                insertion._stageItem        = entry._stageItem;
                insertion._order            = _stageEditOrder++;
                insertion._slot             = slot;
                insertion._bMarkApplyBefore = ( bLastOfGroup && bWaits ) ? SW_TRUE : SW_FALSE;
                _stageInsertions.push_back( insertion );
            }
        }
        return true;
    }

    void TickStageGraph::refreshStageBatches( TickBatchRegistrySubsystem* pBatchRegistry, TickTypeDispatchCache& dispatchCache )
    {
        // 스테이지 항목도 모드의 일괄 함수로 돈다(가상 호출 대신). 자리 키가 같은 타입 · 서브틱을 붙여 두었으므로 이웃한 같은 (함수, 서브틱 id) 를 한 목록으로
        // 묶으면 디스패치가 파도와 같은 잡으로 목록 하나를 함수 한 번에 넘긴다. 한 스테이지에 한 오브젝트의 항목은 하나라 묶어도 오브젝트 안 순서는 그대로다.
        // 순서만 간선이 있는 스테이지는 항목마다 목록 하나다 — 디스패치가 목록마다 태스크를 띄우고 간선(항목 번호)을 그대로 건다.
        for ( TickStage& stage : _stages )
        {
            stage._batches.clear();
            const bool bPerItem = stage._edges.empty() == false;
            for ( const TickStageItem& entry : stage._items )
            {
                const TickItem&  item  = entry._item;
                Component* const pComp = item._pComponent;
                if ( pComp == nullptr )
                {
                    if ( bPerItem )
                        stage._batches.emplace_back(); // 빈 목록 — 항목 번호와 목록 번호를 맞춘다
                    continue;
                }
                const TickBatchFunction pFunction   = dispatchCache.resolveFunction( pBatchRegistry, item );
                const bool              bSameAsLast = bPerItem == false && stage._batches.empty() == false && stage._batches.back().isKeyOf( pFunction, item );
                if ( bSameAsLast == false )
                    stage._batches.emplace_back().setKey( pFunction, item );
                stage._batches.back()._elements.push_back( TickBatchElement::make( *pComp, pComp->getOwner() ) );
            }
            stage._runOrders.clear();
            if ( bPerItem )
            {
                // 간선은 레벨 안 DAG 에서 지었고 편집은 빼거나 번호만 민다 — 순환이 생길 수 없다. 프레임마다 다시 정렬하지 않게 여기서 한 번 정한다.
                DependencyGraph dependencyGraph( static_cast<uint32>( stage._items.size() ) );
                for ( const TickStageEdge& edge : stage._edges )
                {
                    dependencyGraph.addDependency( edge._target, edge._source );
                }
                DependencyOrder order = dependencyGraph.sortInDataOrder();
                SW_ASSERT( order.isSorted() );
                stage._runOrders = std::move( order._orders );
            }
        }
    }

    void TickStageGraph::rebuildStages( GameObjectManager& manager, bool bTypeOrder )
    {
        _builtStageGeneration = _stageGeneration;
        SW_PROFILE_COUNT( "GT.Scene.tick.stageRebuilds", 1 ); // 스테이지를 다시 만들었다 — 잦으면 틱 멤버십이 흔들린다
        _stages.clear();
        _stageRemovals.clear(); // 처음부터 다시 짓는다 — 쌓인 편집은 필요 없다
        _stageInsertions.clear();
        _referencedObjectIDSet.clear();
        _stageItemCount = 0;
        if ( _dependentObjectIDSet.empty() )
            return;

        // 의존 오브젝트 목록은 오브젝트 id(만든 순서) 순으로 정렬되어 있다 — 같은 씬이 늘 같은 스테이지를 짓는다.
        vector<TickStageGraphInternal::StageCandidate> candidates;
        uint32                                         objectOrdinal = 0;
        for ( const uint64 objectID : _dependentObjectIDSet )
        {
            GameObject* pObject            = manager.findGameObjectByID( objectID );
            const bool  bObjectNotTickable = pObject == nullptr || pObject->isPendingDestroy() || pObject->isActiveInHierarchy() == false;
            if ( bObjectNotTickable )
                continue;
            bool bAnyCandidate = false;
            for ( const TickItem& item : pObject->getTickItems() )
            {
                optional<TickStageGraphInternal::StageCandidate> candidate = TickStageGraphInternal::makeCandidate( item, objectID, bTypeOrder );
                if ( candidate.has_value() == false )
                    continue;
                candidate->_objectOrdinal = objectOrdinal;
                candidates.push_back( *candidate );
                bAnyCandidate = true;
            }
            if ( bAnyCandidate )
                ++objectOrdinal;
        }

        // 후보 사이가 아닌 선행 조건은 보통 길에서 돈다 — 그 그룹을 찾아 둔다. 가리켜진 오브젝트는 모두 적어, 그것이 바뀌면 다시 짓는다.
        // 같은 대상을 거듭 가리키는 일(한 리더를 따르는 뷰 여럿)이 흔해서 바로 앞에 본 대상의 결과는 다시 찾지 않는다.
        TickStageGraphInternal::CandidateIndex candidateIndex;
        candidateIndex.rebuild( candidates );
        SubTickHandle   lastHandle{};
        optional<uint8> lastExternalGroup;
        vector<uint64>  referencedObjectIDs; // 모아서 한 번에 넣는다(집합의 범위 넣기가 한 번 정렬한다)
        for ( TickStageGraphInternal::StageCandidate& candidate : candidates )
        {
            for ( const SubTickPrerequisite& prerequisite : *candidate._pPrerequisites )
            {
                const SubTickHandle& handle = prerequisite._handle;
                if ( referencedObjectIDs.empty() || referencedObjectIDs.back() != handle._objectID )
                    referencedObjectIDs.push_back( handle._objectID );
                if ( candidateIndex.find( handle._componentID, handle._subTickID ).has_value() )
                    continue;
                if ( handle != lastHandle || lastHandle.isValid() == false )
                {
                    lastHandle        = handle;
                    lastExternalGroup = TickStageGraphInternal::findExternalGroup( manager, handle );
                }
                TickStageGraphInternal::foldExternalGroup( candidate._externalGroup, candidate._externalWriteGroup, lastExternalGroup, prerequisite._type );
            }
        }
        _referencedObjectIDSet.insert( referencedObjectIDs.begin(), referencedObjectIDs.end() );

        TickStageGraphInternal::PrerequisiteGraph graph;
        TickStageGraphInternal::populatePrerequisiteGraph( candidates, candidateIndex, graph );
        TickStageGraphInternal::raiseGroupsToPrerequisites( candidates, graph );

        TickStageGraphInternal::StageBuilder builder{ candidates.size(), objectOrdinal };
        vector<uint32>                       groupMembers;
        groupMembers.reserve( candidates.size() );
        for ( uint32 group = 0; group < TickRegistry::kGroupCount; ++group )
        {
            groupMembers.clear();
            for ( uint32 index = 0; index < candidates.size(); ++index )
            {
                if ( candidates[index]._stageItem._item._group == group )
                    groupMembers.push_back( index );
            }
            builder.appendGroupStages( candidates, groupMembers, graph, static_cast<uint8>( group ), _stages );
        }
        _stageItemCount = static_cast<uint32>( candidates.size() );
    }
} // namespace sw
