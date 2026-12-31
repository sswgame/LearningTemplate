#include "pch.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/deque.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /// 계획 캐시의 상한입니다. 뷰 종류 · 켠 효과 조합이 이보다 많이 오가면 가장 오래 고르지 않은 계획부터 버린다.
        constexpr size_t kMaxPlanCount = 64;
        /// 병렬 기록의 고정 비용 — 잠든 풀을 깨우는 디스패치(~34 us, 깨어 있으면 ~7 us — `TaskSubsystem.cpp` `kSerialBudget`)와 조각마다의 리스트 열기 · 닫기 ·
        /// 제출(DX12 리스트당 ~7 us — `D3D12RHIDevice::executeCommandListInternal`). 조각 수는 이 둘과 가장 긴 조각의 합이 가장 작은 것을 고른다(`ParallelScratch::selectChunks`, 언리얼
        /// `r.RHICmdMinDrawsPerParallelCmdList` 자리 — 그리기 수 대신 잰 시간을 쓴다. 캔버스 · 모듈 패스도 표 없이 같은 자로 잰다).
        /// shortcut: DX12 에서 본 값을 모든 백엔드에 쓴다, 백엔드마다 손익 분기가 갈리면 디바이스가 값을 내게 한다.
        constexpr Duration kParallelDispatchCost = Duration::fromNanoseconds( 34000 );
        constexpr Duration kParallelListCost     = Duration::fromNanoseconds( 7000 );

        /** @brief 접근 목록 둘이 순서를 요구하는지입니다 — 같은 자원이고 둘 다 같은 읽기가 아니면(다른 읽기는 전이가 필요하다). */
        bool hasAccessHazard( const vector<RenderGraphResourceAccess>& listEarlier, const vector<RenderGraphResourceAccess>& listLater )
        {
            for ( const RenderGraphResourceAccess& later : listLater )
            {
                for ( const RenderGraphResourceAccess& earlier : listEarlier )
                {
                    const bool bSameRead = earlier._access == later._access && RenderGraphResourceAccess::isRenderGraphWriteAccess( later._access ) == false;
                    if ( earlier._resource == later._resource && bSameRead == false )
                        return true;
                }
            }
            return false;
        }

        /** @brief 접근 목록 둘이 같은 자원을 하나라도 선언하면 true 입니다(접근이 같은 읽기여도). */
        bool hasSharedResource( const vector<RenderGraphResourceAccess>& listFirst, const vector<RenderGraphResourceAccess>& listSecond )
        {
            for ( const RenderGraphResourceAccess& first : listFirst )
            {
                for ( const RenderGraphResourceAccess& second : listSecond )
                {
                    if ( first._resource == second._resource )
                        return true;
                }
            }
            return false;
        }

        /**
         * @brief `RenderGraph::compile` 의 단계들과 패스 문맥의 표 항목 찾기입니다.
         * @details 컴파일은 노드 사이의 의존 간선을 모으고, Kahn 위상 정렬을 레벨 단위로 돌리고, 순환이면 이름으로 알린다.
         *          표 항목 찾기는 핸들 · SRV · UAV 가 모두 표 항목 하나에서 나오므로 조회가 한 번이다. 문맥의 비공개 값은 부르는 멤버가 인자로 넘긴다.
         */
        struct RenderGraphInternal
        {
            /** @brief 생산자에서 소비자로 향하는 인접 목록과 노드별 진입 차수입니다. */
            struct DependencyGraph
            {
                vector<vector<size_t>> _listAdjacent; ///< 노드 번호 → 소비자 번호들(노드 번호가 0 부터 이어져 해시 표 대신 배열이다)
                vector<uint32>         _listInDegree; ///< 노드 번호 → 진입 차수

                void addEdge( size_t from, size_t to )
                {
                    if ( from == to )
                        return;
                    if ( VectorUtil::addUnique( _listAdjacent[from], to ) )
                        ++_listInDegree[to];
                }
            };

            /** @brief 간선을 모읍니다 — 1) 같은 리소스의 쓰기 사슬(WAW), 2) 읽기와 그 생산자(RAW), 3) 그 읽기와 생산자 다음 쓰기(WAR). */
            static void collectDependencyEdges( const vector<RenderGraph::Node>& listNode, const unordered_map<hashed_string, RenderGraphResourceType>& mapResourceType,
                                                DependencyGraph& outGraph )
            {
                // 1. 리소스마다 그것을 쓰는 패스를 등록 순서대로 모두 모은다.
                unordered_map<hashed_string, vector<size_t>> mapResourceWriter;
                for ( size_t nodeIndex = 0; nodeIndex < listNode.size(); ++nodeIndex )
                {
                    for ( const hashed_string& output : listNode[nodeIndex]._listOutput )
                    {
                        mapResourceWriter[output].push_back( nodeIndex );
                    }
                }

                outGraph._listAdjacent.assign( listNode.size(), vector<size_t>{} );
                outGraph._listInDegree.assign( listNode.size(), 0u );

                // 2. 같은 리소스를 잇따라 쓰는 패스들을 사슬로 연결한다(Write-after-Write 순서).
                for ( const auto& [resource, listWriter] : mapResourceWriter )
                {
                    for ( size_t writerIndex = 0; writerIndex + 1 < listWriter.size(); ++writerIndex )
                    {
                        outGraph.addEdge( listWriter[writerIndex], listWriter[writerIndex + 1] );
                    }
                }

                // 3. 입력을 읽는 소비자마다 맞는 생산자를 찾는다.
                for ( size_t consumerIndex = 0; consumerIndex < listNode.size(); ++consumerIndex )
                {
                    for ( const hashed_string& input : listNode[consumerIndex]._listInput )
                    {
                        auto it = mapResourceWriter.find( input );
                        if ( it == mapResourceWriter.end() || it->second.empty() )
                            continue;

                        const vector<size_t>& listWriter    = it->second;
                        size_t                producerIndex = listWriter.front();
                        bool                  bWrittenAhead = false;
                        for ( size_t writerIndex : listWriter )
                        {
                            if ( writerIndex < consumerIndex )
                            {
                                producerIndex = writerIndex;
                                bWrittenAhead = true;
                            }
                        }
                        // 프레임을 넘는 자원을 앞서 쓰는 패스 없이 읽으면 지난 프레임 값을 읽는 것이다(히스토리) — 이번 프레임의 첫 쓰기보다 앞에 와야 한다(WAR).
                        // 첫 쓰기를 생산자로 잡으면 "읽고 → 쓰는" 히스토리가 순환이 된다.
                        const auto typeIt      = mapResourceType.find( input );
                        const bool bPersistent = typeIt != mapResourceType.end() && typeIt->second == RenderGraphResourceType::Persistent;
                        if ( bWrittenAhead == false && bPersistent )
                        {
                            outGraph.addEdge( consumerIndex, listWriter.front() );
                            continue;
                        }
                        outGraph.addEdge( producerIndex, consumerIndex );

                        // 이 읽기가 본 버전(생산자) 다음에 같은 자원을 덮어쓰는 패스는 이 읽기 뒤에 와야 한다(Write-after-Read). 이
                        // 간선이 없으면 W 가 쓰고 A 가 읽고 B 가 다시 쓸 때 A 와 B 가 같은 레벨에 들어간다. 직렬로는 B 가 먼저 돌아 A 가 B 의 출력을
                        // 읽고, 병렬로는 둘이 경합한다. 기준은 선언 순서가 아니라 **쓰기 사슬에서 생산자
                        // 다음**이다. 소비자를 생산자보다 먼저 선언해도 되는 그래프라(앞에 쓰는 이가 없으면 첫 쓰기가 생산자), 선언 순서로 고르면
                        // 생산자 자신을 골라 순환이 된다.
                        for ( size_t chainIndex = 0; chainIndex + 1 < listWriter.size(); ++chainIndex )
                        {
                            if ( listWriter[chainIndex] == producerIndex )
                            {
                                outGraph.addEdge( consumerIndex, listWriter[chainIndex + 1] );
                                break;
                            }
                        }
                    }
                }
            }

            /**
             * @brief Kahn 위상 정렬을 BFS 레벨 단위로 묶어 처리합니다.
             * @details 같은 레벨에 들어온 노드들은 서로 입출력 의존이 없어(동시에 in-degree 가 0이 됨) 안전하게 병렬 기록할 수 있다.
             */
            static void scheduleLevels( const vector<RenderGraph::Node>& listNode, DependencyGraph& graph, vector<vector<hashed_string>>& outListLevel )
            {
                deque<size_t> listReady;
                for ( size_t nodeIndex = 0; nodeIndex < listNode.size(); ++nodeIndex )
                {
                    if ( graph._listInDegree[nodeIndex] == 0 )
                        listReady.push_back( nodeIndex );
                }

                while ( listReady.empty() == false )
                {
                    const size_t           levelSize = listReady.size();
                    vector<hashed_string>& listLevel = outListLevel.emplace_back();
                    listLevel.reserve( levelSize );

                    for ( size_t levelSlot = 0; levelSlot < levelSize; ++levelSlot )
                    {
                        const size_t nodeIndex = listReady.front();
                        listReady.pop_front();
                        listLevel.push_back( listNode[nodeIndex]._name );

                        for ( size_t consumerIndex : graph._listAdjacent[nodeIndex] )
                        {
                            uint32& degree = graph._listInDegree[consumerIndex];
                            if ( degree > 0 )
                                --degree;
                            if ( degree == 0 )
                                listReady.push_back( consumerIndex );
                        }
                    }
                }
            }

            /**
             * @brief 순환을 이름으로 알립니다. 남은 패스는 진입 차수가 0이 되지 못한 것이고, 그 사이의 간선이 순환(과 그 뒤에 매달린 패스)이다.
             * @details "몇 개 중 몇 개" 만으로는 파이프라인 XML 의 입출력을 손으로 따라가야 하므로 무엇이 무엇을 기다리다 남았는지 적는다.
             */
            static void reportCycle( const vector<RenderGraph::Node>& listNode, DependencyGraph& graph, size_t scheduledCount, size_t activeCount )
            {
                StringBuilder<constant::buffer::kMax4096> waits;
                for ( size_t producerIndex = 0; producerIndex < graph._listAdjacent.size(); ++producerIndex )
                {
                    if ( graph._listInDegree[producerIndex] == 0 )
                        continue;
                    for ( size_t consumerIndex : graph._listAdjacent[producerIndex] )
                    {
                        if ( graph._listInDegree[consumerIndex] > 0 )
                            waits.appendFormat( "\n  '%#' waits on '%#'", listNode[consumerIndex]._name.c_str(), listNode[producerIndex]._name.c_str() );
                    }
                }
                SW_LOG_ERROR_ID( "Renderer.GraphCycle", "Render graph has a cycle - %#/%# active passes scheduled; these wait on each other "
                                                        "(a pass reads what a later pass writes, which reads this one's output):%#",
                                 static_cast<uint32>( scheduledCount ), static_cast<uint32>( activeCount ), waits.c_str() );
            }

            /** @brief 표에 등록된 접근 @p access 의 항목입니다(선언 검사 · 오류 없음). 없으면 nullptr 입니다. */
            static const RenderGraphImportedResourceTable::Entry* findRegisteredEntry( const RenderGraphImportedResourceTable* pTable, const RenderGraphResourceAccess& access, uint32 slot )
            {
                return pTable != nullptr ? pTable->findEntry( access._resource, slot, access._viewable ) : nullptr;
            }

            /** @brief 선언한 접근(@p bDeclared)이면 표 항목입니다. 선언하지 않았거나 표에 없으면 패스 이름 @p passName 으로 오류를 남기고 nullptr 입니다. */
            static const RenderGraphImportedResourceTable::Entry* findDeclaredEntry( const RenderGraphImportedResourceTable* pTable, bool bDeclared, const hashed_string& passName,
                                                                                     const RenderGraphResourceAccess& access, uint32 slot )
            {
                if ( bDeclared == false )
                {
                    // 선언하지 않은 접근을 주면 그래프가 그 전이를 내지 않은 자원을 묶는다 — 무효 핸들로 막는다(손으로 묶을 길이 없다).
                    SW_LOG_ERROR_ONCE_ID( "Renderer.GraphUndeclaredAccess", "Render graph pass '%#' asked for '%#' with an access it did not declare - it gets no handle", passName.c_str(),
                                          access._resource.c_str() );
                    return nullptr;
                }
                const RenderGraphImportedResourceTable::Entry* const pEntry = findRegisteredEntry( pTable, access, slot );
                if ( pEntry == nullptr )
                {
                    SW_LOG_ERROR_ONCE_ID( "Renderer.GraphUnregisteredResource", "Render graph pass '%#' declared '%#' but nothing registered slot %# this frame - it gets no handle", passName.c_str(),
                                          access._resource.c_str(), slot );
                }
                return pEntry;
            }

            /** @brief `recordOnWorkers` 의 병렬 본문입니다. 일감은 읽기만 하고 일감마다 제 리스트에 쓴다. */
            struct RecordTaskRun
            {
                const vector<TaskDelegate>& _listRecord;
                const TaskDelegate&         _callerJob; ///< 부른 스레드만 할 수 있는 일(묶이지 않았으면 없다)
                thread::id                  _callerThreadID;
                MonotonicNanoseconds        _callerEnd;                 ///< 부른 스레드가 제 일감을 끝낸 때 — 부른 스레드만 쓰고 읽는다
                uint32                      _callerSlotCount{ 0 };      ///< 앞에 비워 둔 번호 수. 부른 스레드는 대개 0 번부터 집으므로, 제 일을 하는 동안 기록 일감을 쥐고 있지 않게 한다
                uint8                       _bCallerJobDone{ SW_TRUE }; ///< 부른 스레드만 쓰고 읽는다

                void runCallerJob()
                {
                    if ( _bCallerJobDone != SW_FALSE )
                        return;
                    _bCallerJobDone = SW_TRUE;
                    _callerJob();
                }

                void runRange( uint32 start, uint32 end )
                {
                    const bool bCaller = ThreadUtil::getCurrentThreadID() == _callerThreadID;
                    if ( bCaller )
                        runCallerJob();
                    for ( uint32 slotIndex = MathUtil::max( start, _callerSlotCount ); slotIndex < end; ++slotIndex )
                    {
                        SW_PROFILE_SCOPE( "RT.Graph.recordTask" ); // 여러 스레드의 합. 안쪽 `RT.Pass.execute` 와의 차이가 리스트 열기 · 닫기와 배리어다
                        _listRecord[slotIndex - _callerSlotCount]();
                    }
                    if ( bCaller )
                        _callerEnd = MonotonicClock::now();
                }
            };
        };
    } // namespace

    struct RenderGraph::ParallelScratch
    {
        /**
         * @brief 패스 하나의 몸통 기록 시간을 잰 값입니다 — 마지막 두 번 가운데 작은 쪽을 쓴다.
         * @details 한 프레임만 튄 값(드라이버의 첫 생성 · 스레드가 멈춤)을 그대로 쓰면 다음 프레임이 조각을 스레드 수만큼 늘리고, 그 수의 할당기 · 리스트를 뒤 프레임들이 새로 만든다.
         *          정말 무거워진 패스는 한 프레임 늦게 나뉜다.
         */
        struct RecordCost
        {
            optional<Duration> _last{};
            optional<Duration> _beforeLast{};

            void add( const Duration& cost )
            {
                _beforeLast = _last;
                _last       = cost;
            }
            /** @brief 아직 재지 않았으면 0 이다 — 처음 도는 실행은 이어 기록하며 잰다. */
            Duration estimate() const
            {
                if ( _last.has_value() == false )
                    return Duration::zero();
                return _beforeLast.has_value() && *_beforeLast < *_last ? *_beforeLast : *_last;
            }
        };

        /** @brief 이번 실행의 패스 하나입니다(고른 계획을 실행 차례로 편 것). 몸통이 묶이지 않은 패스도 배리어는 내므로 함께 든다. */
        struct PassEntry
        {
            const Node*                              _pNode{ nullptr };
            const vector<RenderGraphResourceAccess>* _pListAccess{ nullptr }; ///< 이번 계획의 접근
            RecordCost*                              _pRecordCost{ nullptr }; ///< 지난 기록 시간 칸(`_listNodeRecordCost`) — 기록 중에는 이 패스를 기록하는 스레드만 쓴다
            uint32                                   _level{ 0 };             ///< 계획의 레벨 번호 — 같은 레벨의 배리어는 한 번에 낸다
        };

        /**
         * @brief 이어진 패스 묶음 하나와 그것을 기록할 리스트 · 상태입니다. 한 스레드가 조각 하나를 처음부터 끝까지 기록한다.
         * @details 태스크는 이 조각의 메서드에 묶인다(`record`). 메서드 델리게이트는 포인터 둘이라 힙도 노드 팽창도 없다.
         *          주의: `TaskArgs::make` 로 인자를 실으면 태스크마다 프레임마다 힙 할당이 생기고, 인자를 노드 안에 인라인으로 넣으면 노드가 두 배로
         *          부풀어 렌더 그래프 기록이 122µs 에서 196µs 로 느려진다.
         */
        struct RecordChunk
        {
            const RenderGraph*          _pGraph{ nullptr };
            size_t                      _firstEntry{ 0 };
            size_t                      _lastEntry{ 0 }; ///< 마지막 다음
            RenderGraphExecutionContext _context;        ///< 이 조각 안의 추적 상태. 첫 조각이 아니면 빈 채로 시작해 자원의 첫 사용마다 전이를 낸다(앞 조각이 남긴 상태는 RHI 가 제출할 때 맞춘다)
            BarrierBatch                _barrierBatch;
            unique_ptr<IRHICommandList> _pCommandList;
            RHIClosedCommandList        _closed{};

            /** @brief 조각의 패스를 제 리스트에 기록해 닫습니다(태스크 몸통). 그래프와 편 패스 목록은 읽기만 하고, 쓰는 것은 이 조각과 제 패스의 칸뿐이다. */
            void record()
            {
                _pCommandList->beginCommandList();
                _pGraph->beginSeparateList( _pGraph->_listImportedResource, _context, _barrierBatch, *_pCommandList, [this]( auto&& visit )
                {
                    const vector<ParallelScratch::PassEntry>& listEntry = _pGraph->_pParallelScratch->_listEntry;
                    for ( size_t entryIndex = 0; entryIndex < _lastEntry; ++entryIndex )
                    {
                        visit( *listEntry[entryIndex]._pListAccess, static_cast<int64>( entryIndex ) - static_cast<int64>( _firstEntry ) );
                    }
                } );
                _pGraph->recordEntries( _firstEntry, _lastEntry, _context, _barrierBatch, *_pCommandList );
                _closed = _pCommandList->closeCommandList();
            }
        };

        vector<PassEntry>    _listEntry;                  ///< 이번 실행의 패스(실행 차례)
        vector<TaskDelegate> _listRecordTask;             ///< 조각마다의 기록 일감(`recordOnWorkers`)
        size_t               _joinEntry{ 0 };             ///< 앞 그래프의 비동기 결과를 이 패스 앞에서 기다린다. 기다릴 것이 없으면 패스 수
        vector<size_t>       _listChunkFirstEntry;        ///< 고른 조각마다의 첫 패스(`selectChunks`)
        vector<size_t>       _listScratchChunkFirstEntry; ///< 견주는 중인 조각들
        /// @brief 조각의 저장소입니다. 이번 실행이 쓰는 것은 앞의 `_listChunkFirstEntry.size()` 개이고, 리스트 · 용량을 다시 쓰려고 줄이지 않는다.
        vector<RecordChunk> _listChunk;
        /// @brief 노드 인덱스마다 `executeParallel` 이 잰 몸통 기록 시간입니다. 추가 뷰의 `execute` 는 적지 않는다 — 주 시점의 판정이 흐려진다.
        vector<RecordCost> _listNodeRecordCost;
        ClockReference     _clock{ ClockReference::realTime() }; ///< 이번 실행이 기록 시간을 재는 시계
        /// @brief 리스트를 만든 디바이스입니다. 다른 디바이스가 오면 먼저 해제합니다(백엔드 교체).
        IRHIDevice* _pCommandListDevice{ nullptr };

        /**
         * @brief 비용 합 @p total 을 @p chunkCount 등분에 가깝게 가른 조각들의 첫 패스를 @p outListFirstEntry 에 적고, 가장 긴 조각의 비용을 돌려줍니다.
         * @details 다음 패스의 절반을 더해 등분을 넘으면 그 앞에서 가른다. 비동기 결과를 기다리는 자리는 늘 가르고, 다음 패스와 리스트를 나눠 쓰는 패스(`keepListWithNextPass`) 뒤는 가르지 않는다.
         */
        Duration splitEntries( size_t chunkCount, Duration total, vector<size_t>& outListFirstEntry ) const
        {
            outListFirstEntry.clear();
            Duration longest   = Duration::zero();
            Duration chunkCost = Duration::zero();
            for ( size_t entryIndex = 0; entryIndex < _listEntry.size(); ++entryIndex )
            {
                const Duration cost       = _listEntry[entryIndex]._pRecordCost->estimate();
                const bool     bMustSplit = entryIndex == 0 || entryIndex == _joinEntry;
                const bool     bCanSplit  = bMustSplit || _listEntry[entryIndex - 1]._pNode->_bSharesListWithNext == 0;
                const bool     bFull      = ( chunkCost + cost / 2 ) * static_cast<int64>( chunkCount ) > total;
                const bool     bSplit     = bCanSplit && bFull;
                if ( bMustSplit || bSplit )
                {
                    outListFirstEntry.push_back( entryIndex );
                    chunkCost = Duration::zero();
                }
                chunkCost += cost;
                if ( chunkCost > longest )
                    longest = chunkCost;
            }
            return longest;
        }

        /**
         * @brief 이번 실행의 조각을 `_listChunkFirstEntry` 에 고릅니다 — 하나로 이어 기록하는 것부터 @p maxChunkCount 개까지 견줘 끝나는 때가 가장 이른 것.
         * @details 끝나는 때는 나누는 고정 비용과 가장 긴 조각의 합이다. 무엇을 골라도 패스 차례와 상태 전이는 같아 GPU 결과는 그대로다.
         */
        void selectChunks( size_t maxChunkCount )
        {
            _listChunkFirstEntry.assign( 1, size_t{ 0 } );
            Duration total = Duration::zero();
            for ( const PassEntry& entry : _listEntry )
            {
                total += entry._pRecordCost->estimate();
            }
            Duration best = total + kParallelListCost;
            for ( size_t chunkCount = 2; chunkCount <= maxChunkCount; ++chunkCount )
            {
                const Duration longest    = splitEntries( chunkCount, total, _listScratchChunkFirstEntry );
                const size_t   splitCount = _listScratchChunkFirstEntry.size();
                const Duration estimated  = kParallelDispatchCost + kParallelListCost * static_cast<int64>( splitCount ) + longest;
                if ( splitCount > maxChunkCount || estimated >= best )
                    continue;
                best = estimated;
                _listChunkFirstEntry.swap( _listScratchChunkFirstEntry );
            }
        }

        /** @brief 조각이 하나뿐이면 비동기 결과를 기다리는 자리에서 가릅니다 — 워커가 기록하는 조각은 리스트를 잘라 기다릴 수 없어 조각 사이에서만 조인한다. */
        void splitAtJoin()
        {
            const bool bJoinsInside = _listChunkFirstEntry.size() == 1 && 0 < _joinEntry && _joinEntry < _listEntry.size();
            if ( bJoinsInside )
                _listChunkFirstEntry.push_back( _joinEntry );
        }
    };

    struct RenderGraph::QueueState
    {
        /// @brief 낸 묶음의 신호입니다(`submitHeldAsyncBatch`). 제출이 실패했거나 아직 내지 않았으면 빈 지점이다.
        RHIQueueSyncPoint _batchPoint{};
        /// @brief 기록은 끝났고 아직 내지 않은 포크입니다 — 포크 앞의 그래픽스 리스트와 묶음 리스트(`submitHeldAsyncBatch` 가 비운다).
        RHIClosedCommandList _heldGraphics{};
        RHIClosedCommandList _heldBatch{};
        /// @brief 조인하지 않고 남긴 묶음의 접근 · 미뤄 둔 되돌림 전이입니다(`joinPendingAsync` 가 비운다).
        vector<RenderGraphResourceAccess> _listPendingAccess;
        vector<RenderGraphBarrier>        _listPendingBarrier;
        /// @brief 열린 리스트 없이 조인할 때(`joinPendingAsync( nullptr )`) 쓰는 리스트와 마지막 큐 실행의 디바이스입니다.
        unique_ptr<IRHICommandList> _pJoinCommandList;
        IRHIDevice*                 _pDevice{ nullptr };
        uint8                       _bPending{ SW_FALSE }; ///< 조인하지 않은 묶음이 있다 — 아직 내지 않아 신호가 없는 묶음도 든다

        void clearPending()
        {
            _bPending     = SW_FALSE;
            _batchPoint   = RHIQueueSyncPoint{};
            _heldGraphics = RHIClosedCommandList{};
            _heldBatch    = RHIClosedCommandList{};
            _listPendingAccess.clear();
            _listPendingBarrier.clear();
        }
    };

    struct RenderGraph::BufferPool
    {
        /// @brief 이만큼 이어서 쓰이지 않은 칸은 놓는다(`allocateBuffers` 횟수 — 첨부 풀의 쉰 프레임과 같은 뜻).
        static constexpr uint32 kIdleRunsBeforeRelease = 120;

        struct Request
        {
            hashed_string _name;
            BufferDesc    _desc;
            uint32        _firstLevel;
            uint32        _lastLevel;
        };
        struct Slot
        {
            RHIStructuredBuffer _buffer;
            RHIBufferUsage      _usage;
            uint32              _elementSize;
            uint32              _lastLevel; ///< 이번 실행에서 이 칸을 쓴 마지막 레벨(쓰지 않았으면 무효)
            uint32              _idleRuns;
        };

        vector<Request> _listRequest;
        vector<Slot>    _listSlot;
        IRHIDevice*     _pDevice{ nullptr }; ///< 칸을 만든 디바이스

        /** @brief 레벨 구간이 겹치지 않는 같은 모양의 칸입니다 — 이미 충분히 큰 가장 작은 칸, 없으면 이번 실행이 아직 쓰지 않아 키울 수 있는 칸, 그것도 없으면 새 칸. */
        Slot& allocateSlot( const Request& request )
        {
            Slot* pReuse = nullptr;
            for ( Slot& slot : _listSlot )
            {
                const bool bUnused        = slot._lastLevel == constant::InvalidIndex::kUint32;
                const bool bFree          = bUnused || slot._lastLevel < request._firstLevel;
                const bool bFits          = slot._buffer._capacityElements >= request._desc._elementCount;
                const bool bSameShape     = slot._usage == request._desc._usage && slot._elementSize == request._desc._elementSize;
                const bool bTooSmallInUse = bFits == false && bUnused == false;
                const bool bCandidate     = bSameShape && bFree && bTooSmallInUse == false;
                if ( bCandidate == false )
                    continue;
                const bool bBetter = pReuse == nullptr || ( bFits && ( pReuse->_buffer._capacityElements < request._desc._elementCount || slot._buffer._capacityElements < pReuse->_buffer._capacityElements ) );
                if ( bBetter )
                    pReuse = &slot;
            }
            if ( pReuse == nullptr )
            {
                _listSlot.push_back( Slot{ RHIStructuredBuffer{}, request._desc._usage, request._desc._elementSize, constant::InvalidIndex::kUint32, 0 } );
                pReuse = &_listSlot.back();
            }
            pReuse->_lastLevel = request._lastLevel;
            pReuse->_idleRuns  = 0;
            return *pReuse;
        }

        /** @brief 칸을 모두 놓습니다(칸을 만든 디바이스로). 요청 목록과 디바이스는 그대로다. */
        void releaseSlots()
        {
            for ( Slot& slot : _listSlot )
            {
                slot._buffer.release( _pDevice );
            }
            _listSlot.clear();
        }
    };

    RenderGraph::RenderGraph()
        : _pParallelScratch{ make_unique<ParallelScratch>() }
        , _pBufferPool{ make_unique<BufferPool>() }
        , _pQueueState{ make_unique<QueueState>() }
    {
    }

    RenderGraph::~RenderGraph() = default;

    void RenderGraph::releaseDeviceResources()
    {
        _pParallelScratch->_listEntry.clear();
        _pParallelScratch->_listChunk.clear();
        _pParallelScratch->_listNodeRecordCost.clear(); // `clear()` 가 여기를 지난다 — 다음 그래프의 노드 번호는 다른 패스다
        _pParallelScratch->_pCommandListDevice = nullptr;
        _pBufferPool->releaseSlots();
        _pBufferPool->_listRequest.clear();
        _pBufferPool->_pDevice = nullptr;
        _pQueueState->clearPending();
        _pQueueState->_pJoinCommandList.reset();
        _pQueueState->_pDevice = nullptr;
    }

    optional<RHIBufferState> RenderGraphResourceAccess::findRenderGraphBufferState( RenderGraphAccess access )
    {
        const RenderGraphAccessState& state = EnumNameCache::getEnumData<RenderGraphAccessState>( access );
        return state._bBuffer != 0 ? optional<RHIBufferState>{ state._bufferState } : nullopt;
    }

    optional<RHITextureState> RenderGraphResourceAccess::findRenderGraphTextureState( RenderGraphAccess access )
    {
        const RenderGraphAccessState& state = EnumNameCache::getEnumData<RenderGraphAccessState>( access );
        return state._bTexture != 0 ? optional<RHITextureState>{ state._textureState } : nullopt;
    }

    bool RenderGraphPassContext::isDeclared( const RenderGraphResourceAccess& access ) const
    {
        if ( _pListAccess == nullptr )
            return false;
        for ( const RenderGraphResourceAccess& declared : *_pListAccess )
        {
            const bool bSameAccess = declared._resource == access._resource && declared._access == access._access && declared._viewable == access._viewable;
            if ( bSameAccess )
                return true;
        }
        return false;
    }

    bool RenderGraphPassContext::isFirstWriter( const hashed_string& name ) const
    {
        return _pListAccess != nullptr && ContainerUtil::containsIf( *_pListAccess, [&name]( const RenderGraphResourceAccess& access )
        { return access._bFirstWrite != 0 && access._resource == name; } );
    }

    uint64 RenderGraphPassContext::findRegisteredHandle( const RenderGraphResourceAccess& access, uint32 slot ) const
    {
        const RenderGraphImportedResourceTable::Entry* const pEntry = RenderGraphInternal::findRegisteredEntry( _pResourceTable, access, slot );
        return pEntry != nullptr ? pEntry->_handle : 0;
    }

    uint64 RenderGraphPassContext::findDeclaredHandle( const RenderGraphResourceAccess& access, uint32 slot ) const
    {
        const RenderGraphImportedResourceTable::Entry* const pEntry = RenderGraphInternal::findDeclaredEntry( _pResourceTable, isDeclared( access ), _passName, access, slot );
        return pEntry != nullptr ? pEntry->_handle : 0;
    }

    RHIBufferSRVIndex RenderGraphPassContext::findDeclaredSRV( const RenderGraphResourceAccess& access, uint32 slot ) const
    {
        const RenderGraphImportedResourceTable::Entry* const pEntry = RenderGraphInternal::findDeclaredEntry( _pResourceTable, isDeclared( access ), _passName, access, slot );
        return pEntry != nullptr ? pEntry->_srv : kInvalidDescriptorIndex;
    }

    RHIUnorderedAccessIndex RenderGraphPassContext::getBufferUAV( RenderGraphBufferUAV handle, uint32 slot ) const
    {
        const RenderGraphImportedResourceTable::Entry* const pEntry = RenderGraphInternal::findDeclaredEntry( _pResourceTable, isDeclared( handle ), _passName, handle, slot );
        return pEntry != nullptr ? pEntry->_uav : kInvalidDescriptorIndex;
    }

    void RenderGraphPassContext::uavBarrier( RenderGraphBufferUAV handle, uint32 slot ) const
    {
        const RHIBufferHandle buffer{ findDeclaredHandle( handle, slot ) };
        if ( buffer != nullptr && _pCommandList != nullptr )
            _pCommandList->uavBarrier( buffer );
    }

    IRHIPassCommandList* RenderGraphPassContext::getCommandList() const
    {
        return _pCommandList;
    }

    void RenderGraphPassContext::uavBarrier( RenderGraphTextureUAV handle, uint32 slot ) const
    {
        const RHITextureHandle texture{ findDeclaredHandle( handle, slot ) };
        if ( texture != nullptr && _pCommandList != nullptr )
            _pCommandList->uavBarrierTexture( texture );
    }

    void RenderGraphPassContext::transitionDeclared( const RenderGraphResourceAccess& declared, RenderGraphAccess target, uint32 slot ) const
    {
        const uint64 handle = findDeclaredHandle( declared, slot );
        if ( handle == 0 || _pCommandList == nullptr )
            return;
        const bool                      bBuffer      = declared._viewable == RHIViewableType::Buffer;
        const optional<RHIBufferState>  bufferState  = bBuffer ? RenderGraphResourceAccess::findRenderGraphBufferState( target ) : optional<RHIBufferState>{};
        const optional<RHITextureState> textureState = bBuffer ? optional<RHITextureState>{} : RenderGraphResourceAccess::findRenderGraphTextureState( target );
        if ( bufferState.has_value() )
        {
            _pCommandList->transitionBuffer( RHIBufferHandle{ handle }, *bufferState );
        }
        else if ( textureState.has_value() )
        {
            const RHITextureTransition transition{ RHITextureHandle{ handle }, *textureState };
            _pCommandList->transitionTextures( &transition, 1 );
        }
        else
        {
            // 자원 종류에 없는 접근(버퍼의 첨부 접근 · 텍스처의 복사 접근)이다 — 낼 상태가 없어 추적도 바꾸지 않는다.
            SW_LOG_ERROR_ONCE_ID( "Renderer.GraphTransitionWithoutState", "Render graph pass '%#' transitions '%#' to an access this resource type has no state for - nothing is issued", _passName.c_str(),
                                  declared._resource.c_str() );
            return;
        }
        if ( _pListExitAccess != nullptr )
            _pListExitAccess->push_back( RenderGraphResourceAccess{ declared._resource, target, declared._viewable } );
    }

    /**
     * @brief 그래프에 새 패스 노드를 등록합니다.
     */
    bool RenderGraph::addPass( const hashed_string& passName, vector<RenderGraphResourceAccess> listAccess, RenderGraphPassExecuteFunction execute, RHIQueueType queue, uint32 payload )
    {
        for ( size_t index = 0; index < listAccess.size(); ++index )
        {
            const RenderGraphResourceAccess& access = listAccess[index];
            if ( queue == RHIQueueType::AsyncCompute && RenderGraphResourceAccess::isRenderGraphGraphicsOnlyAccess( access._access ) )
            {
                SW_LOG_ERROR_ID( "Renderer.GraphAsyncAttachment", "Render graph pass '%#' runs on the async compute queue but declares '%#' as an attachment - the pass is ignored",
                                 passName.c_str(), access._resource.c_str() );
                return false;
            }
            for ( size_t other = 0; other < index; ++other )
            {
                if ( listAccess[other]._resource == access._resource )
                {
                    // 한 패스가 한 자원을 두 접근으로 적으면 어느 상태로 둘지 정할 수 없다 — 읽고 쓰는 자원은 UAV 하나다.
                    SW_LOG_ERROR_ID( "Renderer.GraphDuplicateAccess", "Render graph pass '%#' declares '%#' twice - the pass is ignored", passName.c_str(), access._resource.c_str() );
                    return false;
                }
            }
        }
        // 이름은 패스의 키다(실행 순서, 레벨, 이름에서 노드를 찾는 테이블). 같은 이름을 받으면 그 테이블이 뒤의 것으로 덮여 한 패스는 두 번,
        // 다른 하나는 한 번도 돌지 않고, 병렬 기록에서는 두 작업 스레드가 같은 커맨드 리스트에 쓴다. 그래서 거절한다.
        for ( const Node& existing : _listNode )
        {
            if ( existing._name == passName )
            {
                SW_LOG_ERROR_ID( "Renderer.GraphDuplicatePass", "Render graph pass '%#' is declared twice - the second declaration is ignored", passName.c_str() );
                return false;
            }
        }

        Node node;
        node._name = passName;
        for ( const RenderGraphResourceAccess& access : listAccess )
        {
            ( RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access ) ? node._listOutput : node._listInput ).push_back( access._resource );
        }
        node._listAccess = std::move( listAccess );
        node._execute    = std::move( execute );
        node._queue      = queue;
        node._payload    = payload;
        _listNode.push_back( std::move( node ) );
        return true;
    }

    void RenderGraph::importResource( const hashed_string& name, RHIViewableType type, RenderGraphAccess initialAccess )
    {
        // 파이프라인이 Persistent 로 선언한 자원(HZB · 입자 상태)은 그 종류를 지킨다 — 들이기는 처음 접근만 정한다.
        if ( getResourceType( name ) == RenderGraphResourceType::Transient )
            declareResource( name, RenderGraphResourceType::External );
        for ( RenderGraphResourceAccess& imported : _listImportedResource )
        {
            if ( imported._resource == name )
            {
                imported = RenderGraphResourceAccess{ name, initialAccess, type };
                return;
            }
        }
        _listImportedResource.push_back( RenderGraphResourceAccess{ name, initialAccess, type } );
    }

    void RenderGraph::importResources( const RenderGraphImportedResourceTable& table )
    {
        _listImportedResource.clear();
        _pBufferPool->_listRequest.clear();
        for ( const uint32 entryIndex : table.getFirstEntries() )
        {
            const RenderGraphImportedResourceTable::Entry& entry = table.getEntries()[entryIndex];
            if ( entry._bGraphOwned == false )
                importResource( entry._name, entry._viewable, entry._initialAccess );
        }
    }

    void RenderGraph::createBuffer( const hashed_string& name, const BufferDesc& desc )
    {
        SW_ASSERT( getResourceType( name ) == RenderGraphResourceType::Transient && desc._elementSize > 0 && desc._elementCount > 0 );
        const ResourceLifetime* pLifetime = findResourceLifetime( name );
        if ( pLifetime == nullptr )
            return;
        _pBufferPool->_listRequest.push_back( BufferPool::Request{ name, desc, pLifetime->_firstLevel, pLifetime->_lastLevel } );
    }

    void RenderGraph::allocateBuffers( IRHIDevice& device, RenderGraphImportedResourceTable& table )
    {
        BufferPool& pool = *_pBufferPool;
        if ( pool._pDevice != &device )
        {
            pool.releaseSlots();
            pool._pDevice = &device;
        }
        for ( BufferPool::Slot& slot : pool._listSlot )
        {
            slot._lastLevel = constant::InvalidIndex::kUint32;
            ++slot._idleRuns;
        }
        // 먼저 시작하는 것부터 — 앞에서 끝난 칸을 뒤의 것이 다시 쓴다.
        VectorUtil::sort<SortStability::Stable>( pool._listRequest, []( const BufferPool::Request& left, const BufferPool::Request& right )
        { return left._firstLevel < right._firstLevel; } );
        for ( const BufferPool::Request& request : pool._listRequest )
        {
            const bool        bSRV = EnumUtil::hasFlag( request._desc._usage, RHIBufferUsage::Structured );
            const bool        bUAV = EnumUtil::hasFlag( request._desc._usage, RHIBufferUsage::UnorderedAccess );
            BufferPool::Slot& slot = pool.allocateSlot( request );
            if ( slot._buffer.ensureCapacity( &device, request._desc._elementSize, request._desc._elementCount, request._desc._usage, bSRV, bUAV, nullptr ) )
                table.registerGraphBuffer( request._name, slot._buffer );
        }
        for ( BufferPool::Slot& slot : pool._listSlot )
        {
            if ( slot._idleRuns >= BufferPool::kIdleRunsBeforeRelease )
                slot._buffer.release( &device );
        }
        VectorUtil::removeIf( pool._listSlot, []( const BufferPool::Slot& slot )
        { return slot._buffer.isValid() == false; } );
    }

    void RenderGraph::beginExecution( RenderGraphExecutionContext& context ) const
    {
        seedImportedAccesses( context, _listImportedResource );
    }

    void RenderGraph::seedImportedAccesses( RenderGraphExecutionContext& context, const vector<RenderGraphResourceAccess>& listImported )
    {
        context.reset();
        for ( const RenderGraphResourceAccess& imported : listImported )
        {
            // 텍스처의 실제 레이아웃은 백엔드가 안다(새로 만든 텍스처) — 심지 않아 첫 사용이 늘 전이를 요구한다(`importResource`).
            if ( imported._viewable == RHIViewableType::Buffer )
                context.seedAccess( imported._resource, imported._access );
        }
    }

    template <typename FnForEachPass>
    void RenderGraph::beginSeparateList( const vector<RenderGraphResourceAccess>& listImported, RenderGraphExecutionContext& context, BarrierBatch& batch, IRHICommandList& list,
                                         FnForEachPass&& forEachPass ) const
    {
        context.reset();
        batch.clear();
        for ( const RenderGraphResourceAccess& imported : listImported )
        {
            // 선언 없이 읽는 패스는 읽기로 들인 버퍼에만 있다. 비동기 컴퓨트가 아직 쓰는 것은 조인 전에 옮기지 않는다.
            const bool bReadImport = imported._viewable == RHIViewableType::Buffer && RenderGraphResourceAccess::isRenderGraphWriteAccess( imported._access ) == false;
            const bool bPending    = _pAsyncProducer != nullptr && _pAsyncProducer->isPendingResource( imported._resource );
            if ( bReadImport == false || bPending )
                continue;
            // 이 리스트의 첫 패스 뒤에서 쓰는 패스가 있고, 리스트 앞에서는 아무도 쓰지 않았을 때만 요청한다(앞에서 썼으면 들인 접근에 있다고 볼 수 없다).
            bool bWrittenBefore = false;
            bool bWrittenLater  = false;
            bool bFirstDeclares = false;
            forEachPass( [&]( const vector<RenderGraphResourceAccess>& listAccess, int64 offset )
            {
                for ( const RenderGraphResourceAccess& access : listAccess )
                {
                    if ( access._resource != imported._resource )
                        continue;
                    const bool bWrite = RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access );
                    bWrittenBefore    = bWrittenBefore || ( offset < 0 && bWrite );
                    bFirstDeclares    = bFirstDeclares || offset == 0;
                    bWrittenLater     = bWrittenLater || ( offset > 0 && bWrite );
                }
            } );
            const bool bNeedsEntryRequest = bWrittenLater && bFirstDeclares == false;
            if ( bNeedsEntryRequest && bWrittenBefore == false )
                requestBarrier( context, imported, batch );
        }
        issueBarriers( context, batch, &list );
    }

    void RenderGraph::recordPassBody( RenderGraphExecutionContext& context, const Node& node, const vector<RenderGraphResourceAccess>& listAccess, BarrierBatch& batch,
                                      IRHICommandList* pCmdList ) const
    {
        if ( _pfnPassBarrier != nullptr && pCmdList != nullptr )
            _pfnPassBarrier( *pCmdList );
        RenderGraphPassContext passContext;
        passContext._passName    = node._name;
        passContext._payload     = node._payload;
        passContext._pListAccess = &listAccess;
        passContext._pUserData   = context._pUserData;
        passContext.setCommandList( pCmdList );
        batch._listExitAccess.clear(); // 용량은 다시 쓴다
        passContext.setExitAccesses( &batch._listExitAccess );
        node._execute( passContext );
        for ( const RenderGraphResourceAccess& exit : batch._listExitAccess )
        {
            context.seedAccess( exit._resource, exit._access );
        }
    }

    bool RenderGraph::selectPlan( const vector<uint8>& listPassState )
    {
        if ( _listPlan.empty() )
            return true;
        const bool bAllRun = VectorUtil::allOf( listPassState, []( uint8 state )
        { return state == 0; } );
        if ( bAllRun )
        {
            _activePlanIndex = 0;
            return true;
        }
        for ( size_t planIndex = 1; planIndex < _listPlan.size(); ++planIndex )
        {
            if ( _listPlan[planIndex]->_listPassState == listPassState )
            {
                // 고른 계획을 맨 뒤로 옮긴다 — `addPlan` 이 상한에서 앞의 것(가장 오래 고르지 않은 것)을 버린다.
                shared_ptr<Plan> pPlan = std::move( _listPlan[planIndex] );
                _listPlan.erase( _listPlan.begin() + static_cast<ptrdiff_t>( planIndex ) );
                _listPlan.push_back( std::move( pPlan ) );
                _activePlanIndex = _listPlan.size() - 1;
                return true;
            }
        }
        return false;
    }

    void RenderGraph::addPlan( const vector<uint8>& listPassState, const unordered_map<hashed_string, hashed_string>& mapForward )
    {
        if ( _listPlan.empty() )
            return;
        SW_PROFILE_COUNT( "RT.Graph.planBuilds", 1 ); // 계획을 새로 지은 수(뷰 · 프레임 그래프) — 처음 보는 켜짐 조합과 상한을 넘겨 버린 조합이 센다
        // 하나만 버린다 — 모두 비우면 상한을 조금 넘는 조합이 도는 장면에서 쓰던 계획까지 프레임마다 다시 짓는다.
        if ( _listPlan.size() >= kMaxPlanCount )
            _listPlan.erase( _listPlan.begin() + 1 );
        Plan plan;
        plan._listPassState = listPassState;
        // 이 레벨에서 이미 놓은 패스들의 접근 — 같은 자원을 다르게 읽거나 쓰는 패스는 다음 작은 레벨로 간다.
        vector<unordered_map<hashed_string, RenderGraphAccess>> listSubLevelAccess;
        for ( const vector<PlanPass>& listLevelPass : _listPlan[0]->_listLevel )
        {
            const size_t firstSubLevel = plan._listLevel.size();
            listSubLevelAccess.clear();
            for ( const PlanPass& source : listLevelPass )
            {
                const uint32 payload = _listNode[source._nodeIndex]._payload;
                if ( payload < listPassState.size() && listPassState[payload] != 0 )
                    continue;
                PlanPass pass;
                pass._nodeIndex = source._nodeIndex;
                pass._listAccess.reserve( source._listAccess.size() );
                for ( const RenderGraphResourceAccess& access : source._listAccess )
                {
                    const bool bTextureRead = access._viewable == RHIViewableType::Texture && RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access ) == false;
                    if ( bTextureRead == false || ContainerUtil::contains( mapForward, access._resource ) == false )
                        pass._listAccess.push_back( access );
                }
                // 가리키는 이름으로 바뀐 읽기는 그 뒤에 — 같은 이름의 선언(쓰기 · 같은 읽기)이 이미 있으면 그것 하나다.
                for ( const RenderGraphResourceAccess& access : source._listAccess )
                {
                    const bool bTextureRead = access._viewable == RHIViewableType::Texture && RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access ) == false;
                    const auto forwardIt    = mapForward.find( access._resource );
                    const bool bNoForward   = forwardIt == mapForward.end() || forwardIt->second.empty();
                    if ( bTextureRead == false || bNoForward )
                        continue;
                    (void)VectorUtil::addUniqueBy<&RenderGraphResourceAccess::_resource>( pass._listAccess, RenderGraphResourceAccess{ forwardIt->second, access._access, access._viewable } );
                }
                size_t subLevel = 0;
                for ( ; subLevel < listSubLevelAccess.size(); ++subLevel )
                {
                    const unordered_map<hashed_string, RenderGraphAccess>& mapAccess = listSubLevelAccess[subLevel];
                    const bool                                             bConflict = ContainerUtil::containsIf( pass._listAccess, [&mapAccess]( const RenderGraphResourceAccess& access )
                    {
                        const auto it = mapAccess.find( access._resource );
                        return it != mapAccess.end() && ( it->second != access._access || RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access ) );
                    } );
                    if ( bConflict == false )
                        break;
                }
                if ( subLevel == listSubLevelAccess.size() )
                {
                    listSubLevelAccess.emplace_back();
                    plan._listLevel.emplace_back();
                }
                for ( const RenderGraphResourceAccess& access : pass._listAccess )
                {
                    listSubLevelAccess[subLevel][access._resource] = access._access;
                }
                plan._listLevel[firstSubLevel + subLevel].push_back( std::move( pass ) );
            }
        }
        markFirstWrites( plan );
        computeQueuePlan( plan );
        _activePlanIndex = _listPlan.size();
        _listPlan.push_back( make_shared<Plan>( std::move( plan ) ) );
    }

    void RenderGraph::selectPlanForRegistered( const RenderGraphImportedResourceTable& table )
    {
        if ( _listPlan.empty() )
            return;
        _listScratchRegisteredState.clear();
        for ( const vector<PlanPass>& listLevelPass : _listPlan[0]->_listLevel )
        {
            for ( const PlanPass& pass : listLevelPass )
            {
                bool bWrites = false;
                bool bActive = false;
                for ( const RenderGraphResourceAccess& access : pass._listAccess )
                {
                    if ( RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access ) == false )
                        continue;
                    bWrites = true;
                    // 그래프가 소유하는(Transient) 자원은 등록 대상이 아니다 — 쓰는 패스는 늘 돈다.
                    bActive = bActive || getResourceType( access._resource ) == RenderGraphResourceType::Transient || table.findSlots( access._resource ) != nullptr;
                }
                const uint32 payload = _listNode[pass._nodeIndex]._payload;
                if ( payload >= _listScratchRegisteredState.size() )
                    _listScratchRegisteredState.resize( static_cast<size_t>( payload ) + 1u, 0 );
                if ( bWrites && bActive == false )
                    _listScratchRegisteredState[payload] = 1;
            }
        }
        if ( selectPlan( _listScratchRegisteredState ) == false )
            addPlan( _listScratchRegisteredState, {} );
        // 계획은 패스 상태로만 다시 쓴다 — 같은 패스가 도는 프레임도 그래프 뒤의 읽기는 다를 수 있어(입자 라이트) 큐 계획만 다시 짠다.
        Plan& plan = *_listPlan[_activePlanIndex];
        if ( plan._listReadAfterGraph != _listReadAfterGraph )
            computeQueuePlan( plan );
        selectAsyncQueue( plan );
    }

    void RenderGraph::recordPassSerial( RenderGraphExecutionContext& context, const PlanPass& pass, BarrierBatch& batch, IRHICommandList* pList ) const
    {
        // 직렬 경로도 병렬과 같은 배리어 추론을 쓴다. 상태만 기록하고 배리어를 내지 않으면 전이가 패스 콜백 안 여기저기에서 즉흥적으로 일어난다.
        batch.clear();
        appendPassBarriers( context, pass._listAccess, batch );
        issueBarriers( context, batch, pList );
        // 패스 문맥은 병렬 실행과 같은 함수가 만든다(`recordPassBody`) — 리스트를 빠뜨린 사본을 두지 않는다.
        const Node& node = _listNode[pass._nodeIndex];
        if ( node._execute.isBound() )
            recordPassBody( context, node, pass._listAccess, batch, pList );
    }

    void RenderGraph::recordPlan( const Plan& plan, const vector<RenderGraphResourceAccess>& listImported, RenderGraphExecutionContext& context, BarrierBatch& batch, IRHICommandList* pList,
                                  RenderGraph* pJoinProducer ) const
    {
        for ( const vector<PlanPass>& listLevelPass : plan._listLevel )
        {
            for ( const PlanPass& pass : listLevelPass )
            {
                if ( pJoinProducer != nullptr && needsAsyncJoin( pass ) )
                    pJoinProducer->joinPendingAsync( pList );
                recordPassSerial( context, pass, batch, pList );
            }
        }
        collectReturnBarriers( context, listImported, batch );
        issueBarriers( context, batch, pList );
    }

    bool RenderGraph::prepareRun( PreparedRun& outRun )
    {
        if ( isCompiled() == false && compile() == false )
            return false;
        outRun._pPlan                = _listPlan[_activePlanIndex];
        outRun._listImportedResource = _listImportedResource;
        return true;
    }

    void RenderGraph::joinAsyncBeforeRun( const PreparedRun& run )
    {
        const bool bReadsPending = ContainerUtil::containsIf( run._pPlan->_listLevel, [this]( const vector<PlanPass>& listLevelPass )
        { return ContainerUtil::containsIf( listLevelPass, [this]( const PlanPass& pass )
          { return needsAsyncJoin( pass ); } ); } );
        if ( bReadsPending )
            _pAsyncProducer->joinPendingAsync( nullptr );
    }

    void RenderGraph::recordRun( PreparedRun& run, RenderGraphExecutionContext& context, IRHICommandList& list ) const
    {
        beginSeparateList( run._listImportedResource, context, run._barrierBatch, list, [&run]( auto&& visit )
        {
            int64 offset = 0; // 리스트의 첫 패스에서 0
            for ( const vector<PlanPass>& listLevelPass : run._pPlan->_listLevel )
            {
                for ( const PlanPass& pass : listLevelPass )
                {
                    visit( pass._listAccess, offset );
                    ++offset;
                }
            }
        } );
        recordPlan( *run._pPlan, run._listImportedResource, context, run._barrierBatch, &list, nullptr );
    }

    void RenderGraph::collectReturnBarriers( RenderGraphExecutionContext& context, const vector<RenderGraphResourceAccess>& listImported, BarrierBatch& outBatch )
    {
        outBatch.clear();
        for ( const RenderGraphResourceAccess& imported : listImported )
        {
            const optional<RenderGraphAccess> lastAccess = context.findAccess( imported._resource );
            if ( lastAccess.has_value() && *lastAccess != imported._access )
                requestBarrier( context, imported, outBatch );
        }
    }

    /**
     * @brief 그래프를 컴파일합니다. 리소스 의존성 기준 Kahn 위상 정렬로 실행 순서를 만듭니다.
     */
    bool RenderGraph::compile()
    {
        using Internal = RenderGraphInternal;
        resetCompiledState();
        if ( _listNode.empty() )
            return false;

        Internal::DependencyGraph graph;
        Internal::collectDependencyEdges( _listNode, _mapResourceType, graph );
        Internal::scheduleLevels( _listNode, graph, _listCompiledLevel );
        const size_t scheduledCount = getCompiledPassCount();
        if ( scheduledCount != _listNode.size() )
        {
            Internal::reportCycle( _listNode, graph, scheduledCount, _listNode.size() );
            _listCompiledLevel.clear();
            return false;
        }

        _mapNameToIndex.clear();
        _mapNameToIndex.reserve( _listNode.size() );
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            _mapNameToIndex[_listNode[nodeIndex]._name] = nodeIndex;
        }
        if ( validateLevelReadAccesses() == false )
        {
            _listCompiledLevel.clear();
            return false;
        }

        // 수명은 실행 순서가 정해진 뒤에야 의미가 있다. "몇 번째 패스에서 처음 또는 마지막으로 쓰이나" 이기 때문이다.
        computeResourceLifetimes();

        Plan fullPlan;
        fullPlan._listLevel.reserve( _listCompiledLevel.size() );
        for ( const vector<hashed_string>& listLevelPass : _listCompiledLevel )
        {
            vector<PlanPass>& listPlanPass = fullPlan._listLevel.emplace_back();
            listPlanPass.reserve( listLevelPass.size() );
            for ( const hashed_string& passName : listLevelPass )
            {
                const size_t nodeIndex = _mapNameToIndex[passName];
                listPlanPass.push_back( PlanPass{ nodeIndex, _listNode[nodeIndex]._listAccess } );
            }
        }
        markFirstWrites( fullPlan );
        computeQueuePlan( fullPlan );
        _listPlan.push_back( make_shared<Plan>( std::move( fullPlan ) ) );
        _listExecutionOrder.reserve( scheduledCount );
        for ( const vector<hashed_string>& listLevelPass : _listCompiledLevel )
        {
            _listExecutionOrder.insert( _listExecutionOrder.end(), listLevelPass.begin(), listLevelPass.end() );
        }
        return true;
    }

    uint32 RenderGraph::getCompiledPassCount() const
    {
        size_t count = 0;
        for ( const vector<hashed_string>& listLevelPass : _listCompiledLevel )
        {
            count += listLevelPass.size();
        }
        return static_cast<uint32>( count );
    }

    bool RenderGraph::validateLevelReadAccesses() const
    {
        // 한 레벨의 배리어는 자원마다 하나다(`requestBarrier`). 같은 레벨의 두 패스가 한 자원을 다른 읽기(셰이더 읽기 · 간접 인자 · 복사 원본)로 읽으면
        // 앞 접근만 GPU 에 나가고 추적은 뒤 접근을 믿는다 — 읽기 상태를 합치는 묶음(언리얼 ERHIAccess 비트 합)이 생길 때까지 컴파일을 멈춘다.
        unordered_map<hashed_string, RenderGraphAccess> mapLevelRead;
        for ( const vector<hashed_string>& listLevelPass : _listCompiledLevel )
        {
            mapLevelRead.clear();
            for ( const hashed_string& passName : listLevelPass )
            {
                const auto indexIt = _mapNameToIndex.find( passName );
                if ( indexIt == _mapNameToIndex.end() )
                    continue;
                for ( const RenderGraphResourceAccess& access : _listNode[indexIt->second]._listAccess )
                {
                    if ( RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access ) )
                        continue;
                    const auto [readIt, bInserted] = mapLevelRead.emplace( access._resource, access._access );
                    if ( bInserted == false && readIt->second != access._access )
                    {
                        SW_LOG_ERROR_ID( "Renderer.GraphMixedReadAccess", "Render graph: '%#' is read two different ways in one level (pass '%#') - the level can carry one read state per resource",
                                         access._resource.c_str(), passName.c_str() );
                        return false;
                    }
                }
            }
        }
        return true;
    }

    void RenderGraph::markFirstWrites( Plan& plan )
    {
        unordered_set<hashed_string> setWritten;
        for ( vector<PlanPass>& listLevelPass : plan._listLevel )
        {
            for ( PlanPass& pass : listLevelPass )
            {
                for ( RenderGraphResourceAccess& access : pass._listAccess )
                {
                    const bool bFirstWrite = RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access ) && setWritten.insert( access._resource ).second;
                    access._bFirstWrite    = bFirstWrite ? 1 : 0;
                }
            }
        }
    }

    void RenderGraph::computeQueuePlan( Plan& plan ) const
    {
        plan._listQueueStep.clear();
        plan._listReadAfterGraph = _listReadAfterGraph;
        plan._bAsyncBatch        = 0;

        // 계획의 도는 패스만 본다(레벨을 편 차례) — 빠진 패스가 간선을 가졌다고 그래픽스로 돌리면 겹칠 컴퓨트를 잃는다.
        vector<const PlanPass*> listPass;
        for ( const vector<PlanPass>& listLevelPass : plan._listLevel )
        {
            for ( const PlanPass& pass : listLevelPass )
            {
                listPass.push_back( &pass );
            }
        }
        const size_t passCount = listPass.size();
        plan._listQueueStep.resize( passCount );
        // 능력이 없으면 선언과 상관없이 그래픽스로 계획한다 — 같은 순서로 돌 뿐 결과는 같다.
        if ( _bAsyncComputeSupported == false )
            return;
        for ( size_t passIndex = 0; passIndex < passCount; ++passIndex )
        {
            if ( _listNode[listPass[passIndex]->_nodeIndex]._queue == RHIQueueType::AsyncCompute )
                plan._listQueueStep[passIndex]._queue = RHIQueueType::AsyncCompute;
        }

        // 뒤의 그래픽스 패스와 같은 자원을 선언한 비동기 패스는 그래픽스로 내린다(`QueueStep`). 내린 패스가 다시 앞의 비동기 패스와 자원을 나눌 수 있어 바뀌지 않을 때까지 돈다.
        // 같은 읽기여도 내린다 — 그 자원의 전이가 컴퓨트 리스트에만 기록되면 그래프 끝에서 포크하는 컴퓨트보다 먼저 도는 그래픽스 패스가 전이 앞에서 읽는다.
        // 남은 비동기 패스는 어느 뒤 그래픽스 패스와도 자원을 나누지 않으므로 그래프의 그래픽스 일이 모두 끝난 뒤에 돌아도 결과가 같다.
        bool bLowered = true;
        while ( bLowered )
        {
            bLowered = false;
            for ( size_t laterIndex = 0; laterIndex < passCount; ++laterIndex )
            {
                if ( plan._listQueueStep[laterIndex]._queue == RHIQueueType::AsyncCompute )
                    continue;
                for ( size_t earlierIndex = 0; earlierIndex < laterIndex; ++earlierIndex )
                {
                    const bool bEarlierAsync = plan._listQueueStep[earlierIndex]._queue == RHIQueueType::AsyncCompute;
                    if ( bEarlierAsync && hasSharedResource( listPass[earlierIndex]->_listAccess, listPass[laterIndex]->_listAccess ) )
                    {
                        plan._listQueueStep[earlierIndex]._queue = RHIQueueType::Graphics;
                        bLowered                                 = true;
                    }
                }
            }
        }
        // 묶음은 리스트 하나라 조인도 하나다 — 한 패스라도 그래프 직후에 읽히는 자원을 선언하면 포크하자마자 묶음 전체를 기다린다. 겹칠 일이 없으니 모두 그래픽스로 돌린다.
        bool bImmediateJoin = false;
        for ( size_t passIndex = 0; passIndex < passCount; ++passIndex )
        {
            if ( plan._listQueueStep[passIndex]._queue != RHIQueueType::AsyncCompute )
                continue;
            for ( const RenderGraphResourceAccess& access : listPass[passIndex]->_listAccess )
            {
                bImmediateJoin = bImmediateJoin || VectorUtil::contains( _listReadAfterGraph, access._resource );
            }
        }
        for ( QueueStep& step : plan._listQueueStep )
        {
            step._bAsyncCandidate = step._queue == RHIQueueType::AsyncCompute && bImmediateJoin == false ? 1 : 0;
            step._queue           = RHIQueueType::Graphics;
        }
        selectAsyncQueue( plan );
    }

    void RenderGraph::selectAsyncQueue( Plan& plan ) const
    {
        uint64 threadCount   = 0;
        bool   bHasCandidate = false;
        size_t stepIndex     = 0;
        for ( const vector<PlanPass>& listLevelPass : plan._listLevel )
        {
            for ( const PlanPass& pass : listLevelPass )
            {
                if ( plan._listQueueStep[stepIndex++]._bAsyncCandidate == 0 )
                    continue;
                bHasCandidate = true;
                threadCount += _listNode[pass._nodeIndex]._dispatchedThreadCount;
            }
        }
        // 묶음은 포크 · 조인 한 번을 함께 내므로 패스마다가 아니라 묶음의 합으로 고른다.
        const bool bAsync = bHasCandidate && threadCount >= _minAsyncThreadCount;
        plan._bAsyncBatch = bAsync ? 1 : 0;
        for ( QueueStep& step : plan._listQueueStep )
        {
            if ( step._bAsyncCandidate != 0 )
                step._queue = bAsync ? RHIQueueType::AsyncCompute : RHIQueueType::Graphics;
        }
    }

    bool RenderGraph::hasPendingAsync() const
    {
        return _pQueueState->_bPending != SW_FALSE;
    }

    bool RenderGraph::isPendingResource( const hashed_string& name ) const
    {
        return ContainerUtil::containsIf( _pQueueState->_listPendingAccess, [name]( const RenderGraphResourceAccess& access )
        { return access._resource == name; } );
    }

    bool RenderGraph::hasPendingAsyncConflict( const vector<RenderGraphResourceAccess>& listAccess ) const
    {
        return hasAccessHazard( _pQueueState->_listPendingAccess, listAccess );
    }

    void RenderGraph::allowAsyncOverlap( const hashed_string& passName )
    {
        for ( Node& node : _listNode )
        {
            if ( node._name == passName )
                node._bOverlapsAsync = 1;
        }
    }

    void RenderGraph::keepListWithNextPass( const hashed_string& passName )
    {
        for ( Node& node : _listNode )
        {
            if ( node._name == passName )
                node._bSharesListWithNext = 1;
        }
    }

    bool RenderGraph::needsAsyncJoin( const PlanPass& planPass ) const
    {
        if ( _pAsyncProducer == nullptr || _pAsyncProducer->hasPendingAsync() == false )
            return false;
        return _listNode[planPass._nodeIndex]._bOverlapsAsync == 0 || _pAsyncProducer->hasPendingAsyncConflict( planPass._listAccess );
    }

    void RenderGraph::notifyQueueBoundary( IRHICommandList& cmd, RenderGraphQueueBoundary boundary )
    {
        if ( _queueBoundary.isBound() )
            _queueBoundary( cmd, boundary );
    }

    void RenderGraph::joinSyncPoints( IRHIDevice& device, IRHICommandList& graphicsList )
    {
        SW_PROFILE_SCOPE( "RT.Graph.asyncJoin" );
        notifyQueueBoundary( graphicsList, RenderGraphQueueBoundary::GraphicsStop );
        device.executeCommandList( graphicsList.closeCommandList() );
        if ( _pQueueState->_batchPoint.isValid() )
            device.waitForAsyncCompute( _pQueueState->_batchPoint );
        graphicsList.beginCommandList();
        notifyQueueBoundary( graphicsList, RenderGraphQueueBoundary::GraphicsResume );
    }

    void RenderGraph::joinPendingAsync( IRHICommandList* pOpenList )
    {
        QueueState& state = *_pQueueState;
        if ( state._bPending == SW_FALSE )
            return;
        SW_ASSERT( hasHeldAsyncBatch() == false ); // 미뤄 둔 포크와 그 뒤의 그래픽스 리스트를 먼저 낸다(`submitHeldAsyncBatch`)
        IRHICommandList* pList = pOpenList;
        if ( pList == nullptr )
        {
            pList = state._pJoinCommandList.get(); // 남기기 전에 `executeOnQueues` 가 마련했다
            pList->beginCommandList();
        }
        joinSyncPoints( *state._pDevice, *pList );
        _barrierBatch.clear();
        _barrierBatch._listBarrier = state._listPendingBarrier;
        issueBarriers( RenderGraphExecutionContext{}, _barrierBatch, pList );
        if ( pOpenList == nullptr )
            state._pDevice->executeCommandList( pList->closeCommandList() );
        state.clearPending();
    }

    bool RenderGraph::hasHeldAsyncBatch() const
    {
        return _pQueueState->_heldBatch.get() != nullptr;
    }

    void RenderGraph::submitHeldAsyncBatch()
    {
        QueueState& state = *_pQueueState;
        if ( hasHeldAsyncBatch() == false )
            return;
        SW_PROFILE_SCOPE( "RT.Graph.asyncFork" );
        // 포크 지점 — 묶음은 이 그래프의 그래픽스 일이 모두 큐에 나간 뒤에 시작한다. 신호는 큐에 넘긴 일에만 걸리므로 리스트를 잘라 먼저 넘긴다.
        state._pDevice->executeCommandList( std::move( state._heldGraphics ) );
        state._batchPoint = state._pDevice->submitAsyncCompute( std::move( state._heldBatch ) );
    }

    bool RenderGraph::executeOnQueues( RenderGraphExecutionContext& context, IRHIDevice& device, IRHICommandList& graphicsList, IRHICommandList* pAsyncList,
                                       RenderGraphFinalJoin finalJoin, IRHICommandList* pResumeList )
    {
        QueueState& state = *_pQueueState;
        SW_ASSERT( state._bPending == SW_FALSE ); // 남긴 묶음은 같은 프레임에 조인한다
        beginExecution( context );
        if ( isCompiled() == false && compile() == false )
            return false;
        const Plan& plan = *_listPlan[_activePlanIndex];
        if ( plan._bAsyncBatch != 0 && pAsyncList == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "RenderGraph.AsyncListMissing", "executeOnQueues: 비동기 컴퓨트 묶음을 계획했는데 비동기 커맨드 리스트를 받지 못했다 - 아무것도 기록하지 않는다" );
            return false;
        }

        // 큐 계획은 고른 계획의 도는 패스로 짠 것이라(`computeQueuePlan`) 레벨을 편 차례가 곧 걸음 번호다.
        // 비동기 패스는 컴퓨트 리스트 하나에 이어 기록한다 — 리스트는 처음 도는 비동기 패스에서 열고 마지막 패스 뒤에 한 번 낸다.
        bool   bAsyncOpen = false;
        size_t orderIndex = 0;
        for ( const vector<PlanPass>& listLevelPass : plan._listLevel )
        {
            for ( const PlanPass& pass : listLevelPass )
            {
                const bool bAsync = plan._listQueueStep[orderIndex++]._queue == RHIQueueType::AsyncCompute;
                if ( bAsync && bAsyncOpen == false )
                {
                    pAsyncList->beginCommandList();
                    notifyQueueBoundary( *pAsyncList, RenderGraphQueueBoundary::ComputeBegin );
                    bAsyncOpen = true;
                }
                IRHICommandList& list              = bAsync ? *pAsyncList : graphicsList;
                const uint64     threadCountBefore = list.getDispatchedThreadCount();
                recordPassSerial( context, pass, _barrierBatch, &list );
                _listNode[pass._nodeIndex]._dispatchedThreadCount = list.getDispatchedThreadCount() - threadCountBefore;
            }
        }

        if ( state._pDevice != &device )
        {
            state._pJoinCommandList.reset(); // 리스트는 만든 디바이스의 것이다
            state._pDevice = &device;
        }
        // 나중 조인이 열린 리스트 없이 올 수 있다(병렬 뷰 그래프) — 리스트를 못 만들면 지금 조인한다.
        bool bDeferJoin = bAsyncOpen && finalJoin == RenderGraphFinalJoin::Deferred;
        if ( bDeferJoin && state._pJoinCommandList == nullptr )
            state._pJoinCommandList = device.createCommandList();
        bDeferJoin                 = bDeferJoin && state._pJoinCommandList != nullptr;
        IRHICommandList* pOpenList = &graphicsList;
        state._batchPoint          = RHIQueueSyncPoint{};
        if ( bAsyncOpen )
        {
            notifyQueueBoundary( *pAsyncList, RenderGraphQueueBoundary::ComputeEnd );
            state._heldBatch = pAsyncList->closeCommandList();
            notifyQueueBoundary( graphicsList, RenderGraphQueueBoundary::GraphicsStop );
            state._heldGraphics   = graphicsList.closeCommandList();
            const bool bHoldBatch = bDeferJoin && pResumeList != nullptr;
            if ( bHoldBatch )
                pOpenList = pResumeList;
            else
                submitHeldAsyncBatch();
            pOpenList->beginCommandList();
            notifyQueueBoundary( *pOpenList, RenderGraphQueueBoundary::GraphicsResume );
        }

        // 신호가 있거나 아직 내지 않았을 때만 기다린다(제출이 실패한 묶음의 지점은 비어 있다) — 기다릴 것이 없으면 조인하지 않는다.
        const bool bHasFinalJoin = hasHeldAsyncBatch() || state._batchPoint.isValid();
        bDeferJoin               = bDeferJoin && bHasFinalJoin;
        if ( bHasFinalJoin && bDeferJoin == false )
            joinSyncPoints( device, *pOpenList );
        collectReturnBarriers( context, _listImportedResource, _barrierBatch );
        if ( bDeferJoin )
        {
            state._bPending  = SW_TRUE;
            size_t stepIndex = 0;
            for ( const vector<PlanPass>& listLevelPass : plan._listLevel )
            {
                for ( const PlanPass& pass : listLevelPass )
                {
                    if ( plan._listQueueStep[stepIndex++]._queue == RHIQueueType::AsyncCompute )
                        state._listPendingAccess.insert( state._listPendingAccess.end(), pass._listAccess.begin(), pass._listAccess.end() );
                }
            }
            // 컴퓨트가 아직 쓰는 자원의 되돌림 전이는 조인 뒤에 낸다.
            for ( const RenderGraphBarrier& barrier : _barrierBatch._listBarrier )
            {
                if ( isPendingResource( barrier._resource ) )
                    state._listPendingBarrier.push_back( barrier );
            }
            VectorUtil::removeIf( _barrierBatch._listBarrier, [this]( const RenderGraphBarrier& barrier )
            { return isPendingResource( barrier._resource ); } );
        }
        issueBarriers( context, _barrierBatch, pOpenList );
        return true;
    }

    /**
     * @brief 컴파일된 위상 순서로 패스 콜백을 실행하고 논리 리소스 전이를 추적합니다.
     */
    bool RenderGraph::execute( RenderGraphExecutionContext& context, IRHICommandList* pCmdList )
    {
        beginExecution( context );

        if ( isCompiled() == false && compile() == false )
            return false;

        recordPlan( *_listPlan[_activePlanIndex], _listImportedResource, context, _barrierBatch, pCmdList, _pAsyncProducer );
        return true;
    }

    bool RenderGraph::executeParallel( RenderGraphExecutionContext& context, TaskSubsystem& taskManager, IRHIDevice& device, ClockReference clock, const TaskDelegate& callerJob )
    {
        SW_PROFILE_SCOPE( "RT.Graph.executeParallel" );

        if ( beginParallel( context, clock ) == false )
            return false;
        ParallelScratch& scratch = *_pParallelScratch;
        if ( scratch._listEntry.empty() )
            return true;

        // 리스트 하나마다 스레드 하나다. 병렬 기록을 못 하는 디바이스는 조각 하나로 낸다 — 리스트 없는 `execute` 로 빠지면 패스가 리스트를 받지 못해 조용히 그려지지 않는다.
        const bool   bParallelRecording = device.getCapabilities()._bParallelCommandRecording != SW_FALSE;
        const size_t threadCount        = size_t{ 1 } + taskManager.getWorkerCount();
        scratch.selectChunks( bParallelRecording ? MathUtil::min( threadCount, scratch._listEntry.size() ) : size_t{ 1 } );
        // 부른 스레드가 제 일을 하는 동안 조각 하나라도 워커가 기록한다 — 이어 기록하는 길은 부른 스레드의 두 일을 합으로 만든다.
        const bool bCallerJob = callerJob.isBound() && bParallelRecording;
        if ( bCallerJob )
            scratch.splitAtJoin();
        if ( prepareRecordChunks( device ) == false )
            return false;

        // 패스 하나의 본문은 대개 수 µs 라 레벨 안에서만 나누면 고정 비용(리스트 · 깨우기)이 이득을 먹는다. 실행 차례를 이어진 조각 몇 개로 잘라 조각을 통째로 나눠 준다.
        // 같은 큐에 대한 제출 순서가 곧 실행 순서라, 기록이 어느 순서로 끝나든 조각 차례대로 내면 GPU 순서는 직렬과 같다.
        if ( scratch._listChunkFirstEntry.size() == 1 && bCallerJob == false )
        {
            if ( callerJob.isBound() )
                callerJob();
            recordAndSubmitSerial( context, device );
            return true;
        }
        SW_PROFILE_SCOPE( "RT.Graph.recordParallel" ); // 기록 · 합류 · 제출
        scratch._listRecordTask.clear();
        appendRecordTasks( context, scratch._listRecordTask );
        recordOnWorkers( taskManager, device, scratch._listRecordTask, callerJob );
        submitParallel( context, device );
        return true;
    }

    bool RenderGraph::prepareParallel( RenderGraphExecutionContext& context, const TaskSubsystem& taskManager, IRHIDevice& device, vector<TaskDelegate>& inoutListRecord, ClockReference clock )
    {
        SW_ASSERT( device.getCapabilities()._bParallelCommandRecording != SW_FALSE );
        if ( beginParallel( context, clock ) == false )
            return false;
        ParallelScratch& scratch = *_pParallelScratch;
        if ( scratch._listEntry.empty() )
        {
            scratch._listChunkFirstEntry.clear(); // 낼 조각이 없다(`submitParallel`)
            return true;
        }
        // 스레드마다 일감 하나다. 먼저 든 일감이 스레드를 다 쓰면 조각을 나눠도 줄만 선다.
        const size_t threadCount = size_t{ 1 } + taskManager.getWorkerCount();
        const size_t freeCount   = threadCount > inoutListRecord.size() ? threadCount - inoutListRecord.size() : size_t{ 1 };
        scratch.selectChunks( MathUtil::min( freeCount, scratch._listEntry.size() ) );
        scratch.splitAtJoin();
        if ( prepareRecordChunks( device ) == false )
            return false;
        appendRecordTasks( context, inoutListRecord );
        return true;
    }

    bool RenderGraph::beginParallel( RenderGraphExecutionContext& context, ClockReference clock )
    {
        if ( isCompiled() == false && compile() == false )
            return false;
        _pParallelScratch->_clock = clock;
        beginExecution( context );
        collectPassEntries();
        return true;
    }

    void RenderGraph::collectPassEntries()
    {
        ParallelScratch& scratch = *_pParallelScratch;
        if ( scratch._listNodeRecordCost.size() < _listNode.size() )
            scratch._listNodeRecordCost.resize( _listNode.size() ); // 아래 엔트리가 칸을 가리키므로 먼저 맞춘다
        scratch._listEntry.clear();
        optional<size_t> joinEntry;
        uint32           level = 0;
        for ( const vector<PlanPass>& listLevelPass : _listPlan[_activePlanIndex]->_listLevel )
        {
            // 레벨의 배리어는 레벨 앞에 모이므로 기다리는 자리도 레벨의 첫 패스 앞이다.
            const bool bJoinAsync = ContainerUtil::containsIf( listLevelPass, [this]( const PlanPass& pass )
            { return needsAsyncJoin( pass ); } );
            if ( bJoinAsync && joinEntry.has_value() == false )
                joinEntry = scratch._listEntry.size();
            for ( const PlanPass& pass : listLevelPass )
            {
                scratch._listEntry.push_back( ParallelScratch::PassEntry{ &_listNode[pass._nodeIndex], &pass._listAccess, &scratch._listNodeRecordCost[pass._nodeIndex], level } );
            }
            ++level;
        }
        scratch._joinEntry = joinEntry.has_value() ? *joinEntry : scratch._listEntry.size();
    }

    bool RenderGraph::prepareRecordChunks( IRHIDevice& device )
    {
        ParallelScratch& scratch = *_pParallelScratch;
        if ( scratch._pCommandListDevice != &device )
        {
            // 지난 디바이스의 리스트만 버린다 — 그래프가 만든 버퍼는 이번 실행 앞에서 `allocateBuffers` 가 이 디바이스로 마련해 표에 적었다(디바이스가 바뀌면 그쪽이 다시 만든다).
            // 예전에는 버퍼 풀까지 놓아, 그래프가 처음 병렬로 도는 프레임(앞 디바이스 없음)에 방금 적은 UAV · SRV 번호가 풀린 채 패스가 걸었다(디퍼드 전환 뒤 타일 분류).
            scratch._listChunk.clear();
            scratch._pCommandListDevice = &device;
        }
        const size_t chunkCount = scratch._listChunkFirstEntry.size();
        if ( scratch._listChunk.size() < chunkCount )
            scratch._listChunk.resize( chunkCount );

        // 모든 조각의 커맨드 리스트를 기록과 제출 전에 마련한다. 만들 수 없으면 아무것도 내지 않고 이 프레임을 실패로 돌려준다.
        // 주의: 기록하다 실패해 직렬 `execute` 로 넘어가면 이미 낸 패스들이 두 번 돌고, 직렬 경로는 커맨드 리스트 없이 기록한다(호출하는 쪽이 병렬로 오기 전에 프레임 리스트를 닫아 제출했다).
        for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            ParallelScratch::RecordChunk& chunk = scratch._listChunk[chunkIndex];
            chunk._pGraph                       = this;
            chunk._firstEntry                   = scratch._listChunkFirstEntry[chunkIndex];
            chunk._lastEntry                    = chunkIndex + 1 < chunkCount ? scratch._listChunkFirstEntry[chunkIndex + 1] : scratch._listEntry.size();
            if ( chunk._pCommandList == nullptr )
                chunk._pCommandList = device.createCommandList();
            if ( chunk._pCommandList == nullptr )
            {
                // 디바이스가 죽으면 매 프레임 여기로 온다. 같은 오류를 끝없이 되풀이하지 않는다(프로세스에 한 번).
                SW_LOG_ERROR_ONCE_ID( "Renderer.GraphCommandListUnavailable", "executeParallel: 패스 '%#' 부터 기록할 커맨드 리스트를 만들지 못했다 - 이 프레임은 아무것도 기록하거나 제출하지 않는다",
                                      scratch._listEntry[chunk._firstEntry]._pNode->_name.c_str() );
                return false;
            }
        }
        SW_PROFILE_COUNT( "RT.Graph.recordChunks", chunkCount ); // 1 이면 이어 기록한다
        SW_PROFILE_COUNT( "RT.Graph.recordPasses", scratch._listEntry.size() );
        return true;
    }

    void RenderGraph::recordEntries( size_t firstEntry, size_t lastEntry, RenderGraphExecutionContext& context, BarrierBatch& batch, IRHICommandList& list ) const
    {
        const ParallelScratch&                    scratch    = *_pParallelScratch;
        const vector<ParallelScratch::PassEntry>& listEntry  = scratch._listEntry;
        size_t                                    levelBegin = firstEntry;
        while ( levelBegin < lastEntry )
        {
            // 레벨의 배리어를 먼저 한 번, 그 뒤 패스를 차례대로 — 같은 리스트 안의 기록 순서가 GPU 순서다. 레벨이 조각 사이에서 갈리면 뒤 조각은 제 패스가 쓰는 자원만 다시 요구한다.
            batch.clear();
            size_t levelEnd = levelBegin;
            while ( levelEnd < lastEntry && listEntry[levelEnd]._level == listEntry[levelBegin]._level )
            {
                appendPassBarriers( context, *listEntry[levelEnd]._pListAccess, batch );
                ++levelEnd;
            }
            issueBarriers( context, batch, &list );
            for ( size_t entryIndex = levelBegin; entryIndex < levelEnd; ++entryIndex )
            {
                const ParallelScratch::PassEntry& entry = listEntry[entryIndex];
                if ( entry._pNode->_execute.isBound() == false )
                    continue;
                const MonotonicNanoseconds start = scratch._clock.now();
                recordPassBody( context, *entry._pNode, *entry._pListAccess, batch, &list );
                entry._pRecordCost->add( scratch._clock.now() - start );
            }
            levelBegin = levelEnd;
        }
    }

    void RenderGraph::recordAndSubmitSerial( RenderGraphExecutionContext& context, IRHIDevice& device )
    {
        const ParallelScratch& scratch    = *_pParallelScratch;
        IRHICommandList&       list       = *scratch._listChunk[0]._pCommandList;
        const size_t           entryCount = scratch._listEntry.size();
        list.beginCommandList();
        recordEntries( 0, scratch._joinEntry, context, _barrierBatch, list );
        if ( scratch._joinEntry < entryCount )
        {
            // 열린 리스트를 잘라 내고 기다린 뒤 이어 쓴다(앞서 기록한 것이 먼저 큐에 가 대기는 그 뒤의 일에만 걸린다).
            _pAsyncProducer->joinPendingAsync( &list );
            recordEntries( scratch._joinEntry, entryCount, context, _barrierBatch, list );
        }
        collectReturnBarriers( context, _listImportedResource, _barrierBatch );
        issueBarriers( context, _barrierBatch, &list );
        device.executeCommandList( list.closeCommandList() );
    }

    void RenderGraph::appendRecordTasks( const RenderGraphExecutionContext& context, vector<TaskDelegate>& inoutListRecord )
    {
        ParallelScratch& scratch = *_pParallelScratch;
        for ( size_t chunkIndex = 0; chunkIndex < scratch._listChunkFirstEntry.size(); ++chunkIndex )
        {
            ParallelScratch::RecordChunk& chunk = scratch._listChunk[chunkIndex];
            chunk._context._pUserData           = context._pUserData;
            inoutListRecord.push_back( SW_DELEGATE_METHOD( TaskDelegate, &ParallelScratch::RecordChunk::record, &chunk ) );
        }
    }

    void RenderGraph::submitParallel( RenderGraphExecutionContext& context, IRHIDevice& device )
    {
        ParallelScratch&                      scratch    = *_pParallelScratch;
        vector<ParallelScratch::RecordChunk>& listChunk  = scratch._listChunk;
        const size_t                          chunkCount = scratch._listChunkFirstEntry.size();
        if ( chunkCount == 0 )
            return;
        SW_PROFILE_SCOPE( "RT.Graph.submitParallel" ); // 안쪽 `RT.Graph.asyncJoin` 과의 차이가 리스트 제출 · 상태 잇기다
        for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            ParallelScratch::RecordChunk& chunk = listChunk[chunkIndex];
            if ( chunk._firstEntry == scratch._joinEntry )
                _pAsyncProducer->joinPendingAsync( nullptr ); // 앞 조각은 모두 냈다. 열린 리스트가 없어 앞 그래프의 리스트로 낸다
            device.executeCommandList( std::move( chunk._closed ) );
            for ( const auto& [resource, access] : chunk._context._listResourceState )
            {
                context.seedAccess( resource, access );
            }
            context._lastTransitionCount += chunk._context._lastTransitionCount;
        }
        collectReturnBarriers( context, _listImportedResource, _barrierBatch );
        if ( _barrierBatch._listBarrier.empty() )
            return;
        IRHICommandList& returnList = *listChunk[0]._pCommandList; // 이미 냈다. 리스트는 프레임 안 재사용을 받는다(`joinSyncPoints` 와 같다)
        returnList.beginCommandList();
        issueBarriers( context, _barrierBatch, &returnList );
        device.executeCommandList( returnList.closeCommandList() );
    }

    void RenderGraph::recordOnWorkers( TaskSubsystem& taskManager, IRHIDevice& device, const vector<TaskDelegate>& listRecord, const TaskDelegate& callerJob )
    {
        if ( listRecord.empty() )
        {
            if ( callerJob.isBound() )
                callerJob();
            return;
        }
        SW_PROFILE_SCOPE( "RT.Graph.recordOnWorkers" ); // 기록 · 합류의 벽시계
        // 이 구간 동안 bindless 레지스트리는 불변이고(기록 중 등록과 해제가 일어나면 읽는 쪽이 dangling 을 잡는다), 여기서 연 리스트는 자원 상태를 제 사본에서 움직인다.
        device.setParallelRecording( true );

        // High 줄이다 — 렌더 스레드가 곧바로 기다리는데 Normal 이면 게임 스레드의 대량 잡(트랜스폼 플러시, 씬 수집) 뒤에 서고, 그 줄이 그대로 프레임 지연이 된다.
        // 태스크 그룹(`joinTaskGroup`)으로 되돌리지 않는다 — 일감마다 태스크 노드를 만드는데, 부른 자리에서 바로 합류하므로 그 노드가 사 주는 것이 없다.
        RenderGraphInternal::RecordTaskRun run{ listRecord, callerJob, ThreadUtil::getCurrentThreadID(), MonotonicClock::now() };
        if ( callerJob.isBound() )
        {
            run._callerSlotCount = 1;
            run._bCallerJobDone  = SW_FALSE;
        }
        TaskSubsystem::parallelFor( &taskManager, static_cast<uint32>( listRecord.size() ) + run._callerSlotCount, ParallelSchedule::serialBelow( 2 ).withPriority( Priority::High ),
                                    SW_DELEGATE_METHOD( ParallelBlockDelegate, &RenderGraphInternal::RecordTaskRun::runRange, &run ) );
        // 이 스레드가 제 몫을 끝내고 남의 일감을 기다린 시간(us). 구간의 벽시계 = 제 몫 + 이 값이다.
        SW_PROFILE_COUNT( "RT.Graph.recordJoinMicros", static_cast<uint64>( ( MonotonicClock::now() - run._callerEnd ).toNanoseconds() ) / static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond ) );
        device.setParallelRecording( false );
        run.runCallerJob(); // 워커가 일감을 모두 집어 부른 스레드가 하나도 받지 못했으면 아직 남았다
    }

    void RenderGraph::appendPassBarriers( RenderGraphExecutionContext& context, const vector<RenderGraphResourceAccess>& listAccess, BarrierBatch& inoutBatch )
    {
        for ( const RenderGraphResourceAccess& access : listAccess )
        {
            requestBarrier( context, access, inoutBatch );
        }
    }

    void RenderGraph::requestBarrier( RenderGraphExecutionContext& context, const RenderGraphResourceAccess& access, BarrierBatch& inoutBatch )
    {
        // 같은 자원을 여러 패스가 요구하면 한 번만 낸다(SceneDepth 처럼 여러 패스가 읽는 자원이 레벨마다 읽기 전이를
        // 여러 번 받지 않게 한다).
        const optional<RenderGraphAccess> before = context.transitionTo( access._resource, access._access );
        // UAV 쓰기 뒤의 UAV 읽기 · 쓰기는 상태가 그대로라도 앞 쓰기를 기다린다(UAV 배리어). UAV 읽기끼리는 기다릴 것이 없다(이미 그 상태 — 아래 같음 판정).
        const bool bUAVAfter   = access._access == RenderGraphAccess::UnorderedAccess || access._access == RenderGraphAccess::UnorderedAccessRead;
        const bool bUAVChain   = before == RenderGraphAccess::UnorderedAccess && bUAVAfter;
        const bool bSameAccess = before == access._access;
        if ( bSameAccess && bUAVChain == false )
            return; // 이미 그 상태다. 낼 배리어가 없다.

        const auto it = inoutBatch._mapBarrierIndex.find( access._resource );
        if ( it != inoutBatch._mapBarrierIndex.end() )
        {
            // 같은 레벨에서 읽기와 쓰기를 함께 요구하는 일은 compile() 이 갈라 놓아 생기지 않는다.
            // 그래도 들어오면 더 강한 쪽(쓰기)을 남긴다.
            if ( RenderGraphResourceAccess::isRenderGraphWriteAccess( access._access ) )
            {
                inoutBatch._listBarrier[it->second]._access      = access._access;
                inoutBatch._listBarrier[it->second]._bFirstWrite = access._bFirstWrite;
            }
            return;
        }

        RenderGraphBarrier barrier{};
        barrier._resource    = access._resource;
        barrier._before      = before;
        barrier._access      = access._access;
        barrier._viewable    = access._viewable;
        barrier._bUAVBarrier = bUAVChain ? 1 : 0;
        barrier._bFirstWrite = access._bFirstWrite;
        inoutBatch._mapBarrierIndex.emplace( access._resource, inoutBatch._listBarrier.size() );
        inoutBatch._listBarrier.push_back( barrier );
    }

    void RenderGraph::issueBarriers( const RenderGraphExecutionContext& context, const BarrierBatch& batch, IRHICommandList* pCmdList ) const
    {
        // 커맨드 리스트가 없어도 콜백은 부른다. 기록할 수 있는지는 받는 쪽의 사정이고, 그래프의 일은
        // "무엇을 바꿔야 하는가" 를 내는 데까지다. GPU 없는 테스트가 추론만 따로 볼 수 있게 하는 이유이기도 하다.
        if ( batch._listBarrier.empty() || _levelPrologue.isBound() == false )
            return;

        RenderGraphLevelContext levelContext;
        levelContext._pListBarrier = &batch._listBarrier;
        levelContext._pCommandList = pCmdList;
        levelContext._pUserData    = context._pUserData;
        _levelPrologue( levelContext );
    }

    void RenderGraph::touchResourceLifetime( const hashed_string& resource, size_t passIndex, uint32 level, bool bWritten )
    {
        const auto it = _mapResourceLifetimeIndex.find( resource );
        if ( it != _mapResourceLifetimeIndex.end() )
        {
            ResourceLifetime& life = _listResourceLifetime[it->second];
            life._lastPassIndex    = passIndex;
            life._lastLevel        = level;
            if ( bWritten )
                life._bWritten = true;
            else
                life._bRead = true;
            return;
        }

        ResourceLifetime life{};
        life._name           = resource;
        life._firstPassIndex = passIndex;
        life._lastPassIndex  = passIndex;
        life._firstLevel     = level;
        life._lastLevel      = level;
        life._bWritten       = bWritten;
        life._bRead          = bWritten == false;
        _mapResourceLifetimeIndex.emplace( resource, _listResourceLifetime.size() );
        _listResourceLifetime.push_back( life );
    }

    const RenderGraph::Node* RenderGraph::findNode( const hashed_string& passName ) const
    {
        const auto it = _mapNameToIndex.find( passName );
        return it != _mapNameToIndex.end() ? &_listNode[it->second] : nullptr;
    }

    void RenderGraph::computeResourceLifetimes()
    {
        _listResourceLifetime.clear();
        _mapResourceLifetimeIndex.clear();

        const uint32 lastLevel = _listCompiledLevel.empty() ? 0 : static_cast<uint32>( _listCompiledLevel.size() - 1 );
        size_t       passIndex = 0;
        for ( uint32 level = 0; level < static_cast<uint32>( _listCompiledLevel.size() ); ++level )
        {
            for ( const hashed_string& passName : _listCompiledLevel[level] )
            {
                const Node& node = _listNode[_mapNameToIndex[passName]];
                for ( const hashed_string& input : node._listInput )
                {
                    touchResourceLifetime( input, passIndex, level, false );
                }
                for ( const hashed_string& output : node._listOutput )
                {
                    touchResourceLifetime( output, passIndex, level, true );
                }
                ++passIndex;
            }
        }
        // 비동기 컴퓨트 패스는 뒤 레벨의 그래픽스 일과 GPU 에서 겹친다 — 그 패스가 쓰는 자원은 그래프 끝까지 산다.
        for ( const Node& node : _listNode )
        {
            if ( node._queue != RHIQueueType::AsyncCompute || _bAsyncComputeSupported == false )
                continue;
            for ( const RenderGraphResourceAccess& access : node._listAccess )
            {
                const auto it = _mapResourceLifetimeIndex.find( access._resource );
                if ( it == _mapResourceLifetimeIndex.end() )
                    continue;
                _listResourceLifetime[it->second]._firstLevel = 0;
                _listResourceLifetime[it->second]._lastLevel  = lastLevel;
            }
        }

        // 그래프보다 오래 사는 자원(히스토리 · 서브시스템의 버퍼)은 그래프 전체를 산다 — 앞뒤 패스 사이의 빈 구간도 내용을 지녀 다른 자원과 메모리를 나눌 수 없다.
        const size_t lastPassIndex = passIndex == 0 ? 0 : passIndex - 1; // 위 반복이 센 컴파일 패스 수
        for ( ResourceLifetime& life : _listResourceLifetime )
        {
            life._type = getResourceType( life._name );
            if ( life._type == RenderGraphResourceType::Transient )
                continue;
            life._firstPassIndex = 0;
            life._lastPassIndex  = lastPassIndex;
            life._firstLevel     = 0;
            life._lastLevel      = lastLevel;
        }

        // 아무도 쓰지 않은 것을 읽는 패스는 지난 프레임 내용이나 0 을 읽는다. 이미지는 그럴듯하게 나오고
        // 로그는 조용하다. 파이프라인 XML 과 코드가 어긋났을 때 실제로 이렇게 조용히 틀렸다.
        // 그래프 밖에서 채우는 자원(External)과 지난 프레임 값을 읽는 자원(Persistent)은 선언이 그 읽기를 말한다 — 경고하지 않는다.
        for ( const ResourceLifetime& life : _listResourceLifetime )
        {
            const bool bReadOnly = life._bRead && life._bWritten == false;
            if ( life._type == RenderGraphResourceType::Transient && bReadOnly )
            {
                SW_LOG_WARNING_ID( "RenderGraph.ResourceReadButNever", "Resource '%#' is read but never written by any pass — reads stale or zeroed content.",
                                   life._name.c_str() );
            }
        }
    }

    RenderGraphResourceType RenderGraph::getResourceType( const hashed_string& name ) const
    {
        const auto it = _mapResourceType.find( name );
        return ( it != _mapResourceType.end() ) ? it->second : RenderGraphResourceType::Transient;
    }

    const RenderGraph::ResourceLifetime* RenderGraph::findResourceLifetime( const hashed_string& name ) const
    {
        const auto it = _mapResourceLifetimeIndex.find( name );
        return ( it != _mapResourceLifetimeIndex.end() ) ? &_listResourceLifetime[it->second] : nullptr;
    }

    /**
     * @brief 모든 패스와 컴파일 상태를 초기화합니다.
     */
    void RenderGraph::clear()
    {
        _listImportedResource.clear();
        _listReadAfterGraph.clear();
        releaseDeviceResources();
        _listNode.clear();
        resetCompiledState();
        _mapNameToIndex.clear();
        _listResourceLifetime.clear();
        _mapResourceLifetimeIndex.clear();
        _mapResourceType.clear();
    }

    void RenderGraph::resetCompiledState()
    {
        _listCompiledLevel.clear();
        _listExecutionOrder.clear();
        _listPlan.clear();
        _activePlanIndex = 0;
    }
} // namespace sw
