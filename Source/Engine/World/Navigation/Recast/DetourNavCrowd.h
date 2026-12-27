/**
 * @file DetourNavCrowd.h
 * @brief DetourCrowd 로 구현한 `INavCrowd` 입니다. 경로 통로(corridor) 따라가기, 모퉁이 미리 돌기, 샘플 회피(RVO 계열), 떨어지기를 한 번의 `update` 로 처리합니다.
 * @details 회피 품질 넷(Low, Medium, Good, High)은 Detour 의 적응 샘플 설정 넷이고 에이전트마다 고른다. 목적지를 내비메시에서 찾지 못한 요청은
 *          이 클래스가 `Failed` 로 기억한다(Detour 는 그런 요청 자체를 받지 않는다).
 *
 *          오프 메시 링크. 경로의 다음 모퉁이가 링크면 DetourCrowd 가 에이전트를 링크 위로 옮긴다(두 끝 사이를 시간으로 보간). 그동안 Detour 는
 *          어느 링크인지 알려 주지 않으므로, 이 클래스가 갱신 직전의 마지막 모퉁이 폴리곤으로 링크를 기억해 상태(`NavCrowdAgentState::_link`)로 낸다.
 *          건너는 동안 바깥이 알린 위치(`syncAgentPosition`)는 무시한다 — 링크 위 위치는 군중이 정한다.
 *
 *          병렬. `update` 의 에이전트별 단계(경로 확인 · 첫 탐색, 경계 · 이웃 · 모퉁이 · 조향, 회피 샘플, 적분, 밀어내기, 이동 — `dtCrowdStep`, 오버레이 패치)를 저마다 청크로 나눠
 *          작업 풀에 낸다. 단계 안에서는 자기 에이전트만 쓰고 남의 값은 그 단계가 쓰지 않는 것만 읽으므로 결과는 청크 수 · 워커 수와 상관없다. 청크마다 자기 질의(`StepScratch`)를 쓴다.
 *          위상 최적화(갱신마다 하나) · 이웃 격자 채우기는 에이전트끼리 차례가 있어 직렬이다.
 *
 *          경로 줄. 줄(`dtPathQueue`)의 탐색은 에이전트 종류의 반복 예산(`_pathSearchIterationsPerUpdate`)만큼 갱신마다 한 번 돌린다. 줄은 자기 질의 객체와 줄 칸만 쓰고
 *          회피 단계는 줄을 만지지 않으므로, 예산 탐색을 회피 단계의 청크와 함께 낸다(직렬 구간 하나가 군중 일의 임계 경로에서 빠진다). 줄에 닿는 차례(요청 → Detour 의 100 번 →
 *          수확 → 예산)는 직렬로 돌 때와 같다. 예산은 반복 수라 끊기는 자리가 실행마다 같다. 탐색 진행은 리플레이 키에 실을 수 없어 키를 뜨거나 입힌 뒤의 첫 갱신은
 *          `restartQueuedSearches` 로 두 쪽 줄을 같은 빈 줄로 맞춘다. 탐색이 기다리는 사이 내비메시가 바뀐 갱신(`RecastNavMesh::getRevision`)도 줄을 다시 세우고, 그 갱신의 예산은
 *          회피 단계가 아니라 수확 앞에서 쓴다 — 바뀌기 전에 끝난 결과는 옛 폴리곤 참조라 받지 않는다.
 *
 *          바깥이 옮긴 자리. `syncAgentPosition` 은 자리만 적고(게임 스레드, 에이전트마다 직렬), 통로를 따라 끌어 옮기는 내비메시 질의는 다음 `update` 의 준비 단계가
 *          청크로 나눠 한다(`PrepareStep` — 링크 기록과 같은 훑기). 그 사이의 요청(목적지 · 멈춤 · 몸 값)은 통로 자리를 읽지 않아 그 자리에서 받던 때와 결과가 같고,
 *          통로를 다시 세우는 요청(순간이동 · 빼기 · 같은 칸의 새 에이전트 · 상태 입히기)은 적어 둔 자리를 버린다.
 *
 *          칸. 상한(`NavAgentTypeDef::_maxCrowdAgentCount`)까지 필요할 때 두 배로 늘린다. 늘려도 번호와 상태는 그대로이고, 갱신 결과는 칸 수와 상관없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Navigation/INavMesh.h"

class dtCrowd;
class dtNavMeshQuery;
class dtObstacleAvoidanceQuery;
class dtPathQueue;

namespace sw
{
    class RecastNavMesh;
    class StateIO;

    /** @class DetourNavCrowd @brief 파일 머리말 참고. */
    class DetourNavCrowd final : public INavCrowd
    {
    public:
        DetourNavCrowd();
        ~DetourNavCrowd() override;

        DetourNavCrowd( const DetourNavCrowd& )            = delete;
        DetourNavCrowd& operator=( const DetourNavCrowd& ) = delete;

        /** @brief @p navMesh 위에 에이전트 @p maxAgentCount 개까지 자라는 군중을 만듭니다. */
        [[nodiscard]] bool initialize( RecastNavMesh& navMesh, uint32 maxAgentCount, float32 maxAgentRadius );
        void               shutdown();

        NavCrowdAgentID    addAgent( const float3& position, const NavCrowdAgentParams& params, NavCrowdAgentID slot ) override;
        void               removeAgent( NavCrowdAgentID agentID ) override;
        void               updateAgentParams( NavCrowdAgentID agentID, const NavCrowdAgentParams& params ) override;
        bool               requestMoveTarget( NavCrowdAgentID agentID, const float3& target ) override;
        void               resetMoveTarget( NavCrowdAgentID agentID ) override;
        void               teleportAgent( NavCrowdAgentID agentID, const float3& position ) override;
        void               syncAgentPosition( NavCrowdAgentID agentID, const float3& position ) override;
        void               update( float32 deltaTime ) override;
        [[nodiscard]] bool tryGetAgentState( NavCrowdAgentID agentID, NavCrowdAgentState& outState ) const override;
        [[nodiscard]] bool writeAgentState( NavCrowdAgentID agentID, vector<uint8>& outBytes ) const override;
        [[nodiscard]] bool readAgentState( NavCrowdAgentID agentID, const vector<uint8>& bytes ) override;
        void               restartPathSearches() const override;
        uint32             getPendingPathSearchCount() const override;
        void               setQueryFilter( const NavQueryFilter& filter ) override;
        uint32             getActiveAgentCount() const override { return _activeAgentCount; }
        uint32             getMaxAgentCount() const override { return _maxAgentCount; }
        void               drawDebug( IPhysicsDebugRenderer& renderer, bool bPath, bool bVelocity ) const override;

    private:
        /** @brief 에이전트 하나가 건너는(또는 곧 건널) 오프 메시 링크입니다. */
        struct LinkTraversal
        {
            float3     _start{};
            float3     _end{};
            float3     _previousPosition{}; ///< 갱신 직전 위치(속도 계산)
            float3     _velocity{};
            NavPolyRef _pendingPoly{ NavPolyRef::Invalid }; ///< 갱신 직전 마지막 모퉁이의 링크 폴리곤(없으면 `Invalid`)
            NavPolyRef _linkPoly{ NavPolyRef::Invalid };    ///< 건너는 링크 폴리곤(아니면 `Invalid`, 링크를 모르면 `kUnknownLinkPoly`)
            uint32     _linkID{ 0 };

            /** @brief 에이전트 상태 바이트(`writeAgentState`)의 링크 칸을 쓰거나 읽습니다. 읽은 폴리곤 참조의 확인은 `readAgentState` 가 한다. */
            void serializeState( StateIO& io );
        };
        /** @brief 에이전트 상태 바이트의 본문입니다(정의는 `.cpp`). 링크 칸은 `LinkTraversal` 을 그대로 싣는다. */
        struct AgentState;
        /** @brief 갱신 단계의 청크 하나가 쓰는 스크래치 질의입니다. 함께 도는 청크는 서로 다른 것을 쓴다. */
        struct StepScratch
        {
            dtNavMeshQuery*           _pNavQuery{ nullptr };
            dtObstacleAvoidanceQuery* _pObstacleQuery{ nullptr };
        };
        /** @brief Detour 의 갱신 단계를 작업 풀에 나눠 냅니다(정의는 `.cpp`). */
        class StepRunner;
        /** @brief 갱신의 준비 단계(적어 둔 바깥 자리 받기 · 링크 기록)를 작업 풀에 나눠 냅니다(정의는 `.cpp`). */
        class PrepareStep;

        /** @brief 에이전트 @p agentCount 개를 나눌 청크만큼 스크래치 질의를 엽니다. */
        [[nodiscard]] bool reserveStepScratch( uint32 agentCount );
        /** @brief 칸이 @p slotCount 개보다 적으면 늘립니다. 상한을 넘거나 메모리가 모자라면 false 이고 군중은 그대로입니다. */
        [[nodiscard]] bool reserveAgentSlots( uint32 slotCount );
        bool               isActiveAgent( NavCrowdAgentID agentID ) const;
        /** @brief 쓰는 중인 에이전트마다 슬롯 차례로 @p function( uint32 agentIndex ) 을 부른다. 정의는 이것만 쓰는 `.cpp` 에 있다. */
        template <typename TFunction>
        void forEachActiveAgent( TFunction&& function ) const;
        /** @brief 에이전트가 링크를 건너기 시작했으면 그 링크(폴리곤 · 번호 · 오른 끝)를 기록합니다. */
        void beginLinkTraversal( LinkTraversal& inoutTraversal ) const;
        /** @brief 칸 @p slot 에 적어 둔 바깥 자리를 버립니다(통로를 다시 세우는 요청이 부른다). 게임 스레드. */
        void discardPushedPosition( size_t slot );
        /** @brief 줄에 탐색을 걸고 결과를 기다리는 에이전트가 있으면 true 입니다(끝났지만 아직 받지 않은 결과도 든다). */
        bool hasQueuedSearch() const;
        /**
         * @brief 줄을 새로 열고(진행 중 탐색 · 주인 잃은 칸 · 줄 차례를 버린다) 경로를 기다리는 에이전트의 탐색을 칸 차례로 다시 세워 @p iterations 만큼 돌립니다.
         * @details 줄을 못 열면 오류를 남기고 군중을 내린다.
         */
        void restartQueuedSearches( dtPathQueue& pathQueue, int32 iterations );

    private:
        dtCrowd*              _pCrowd;
        dtNavMeshQuery*       _pQuery;   ///< 군중 밖 질의(목적지 붙이기, 위치 맞추기)에 쓴다. 요청을 넣는 스레드(게임 스레드)만 쓴다 — `update`(워커)는 쓰지 않는다.
        const RecastNavMesh*  _pNavMesh; ///< 이 군중을 만든 내비메시(링크 찾기 · 경로 줄 다시 열기 · 판 견주기)
        vector<StepScratch>   _stepScratchList;
        vector<uint8>         _failedList;                    ///< 에이전트마다 기록한다. 마지막 요청의 목적지를 찾지 못했다.
        vector<float3>        _targets;                       ///< 에이전트마다 기록한다. 마지막으로 지정한 목적지다(붙이기 전의 값).
        vector<LinkTraversal> _linkList;                      ///< 에이전트마다 기록한다.
        vector<float3>        _pushedPositions;               ///< 에이전트마다 기록한다. 바깥이 옮긴 자리(`syncAgentPosition`) — `_pushedList` 가 선 칸만 뜻이 있다
        vector<uint8>         _pushedList;                    ///< 에이전트마다 기록한다. 바깥이 옮긴 자리를 다음 갱신의 준비 단계가 받아야 한다
        uint32                _pushedCount;                   ///< `_pushedList` 가 선 칸 수 — 준비 단계를 얼마나 잘게 나눌지 정한다
        uint32                _maxAgentCount;                 ///< 데이터의 상한. 지금 칸 수는 `_linkList.size()` 다
        uint32                _activeAgentCount;              ///< 쓰는 중인 에이전트 수. 넣고 뺄 때 센다 — 묻는 쪽(갱신마다 `SceneNavigationSubsystem::launchCrowdUpdates`)이 칸을 훑지 않는다
        int32                 _pathSearchIterationsPerUpdate; ///< 에이전트 종류의 값(`NavAgentTypeDef::_pathSearchIterationsPerUpdate`)
        uint32                _searchedRevision;              ///< 줄의 탐색이 도는 내비메시의 판(`RecastNavMesh::getRevision`). 갱신이 견줘 달라졌으면 기다리는 탐색을 다시 세운다
        mutable uint8         _bRestartPathSearches;          ///< 다음 갱신이 줄을 다시 세운다(`restartPathSearches`). 키를 뜨는 const 길도 세우므로 mutable 이다.
    };
} // namespace sw
