/**
 * @file NavAgentCrowdSync.h
 * @brief 에이전트 컴포넌트와 군중 사이를 옮깁니다 — 요청(목적지 · 멈춤 · 순간이동)과 자리를 군중에 넣고, 군중 결과를 오브젝트 · 캐릭터 컨트롤러에 씁니다.
 *        부모 없는 오브젝트의 자리 · 회전은 쓰기 목록으로 모아 부른 쪽이 `GameObjectManager::applyTransformBatch` 한 번에 적용한다(물리 `ScenePhysicsSubsystem::queuePoseWrite` 와 같은 길).
 * @details 에이전트를 무엇이 움직이는지(`NavAgentDriveMode`), 순간이동으로 보는 거리, 몸을 돌리는 규칙이 바뀔 때만 이 파일이 바뀝니다.
 *          `SceneNavigationSubsystem::update` 가 에이전트마다 게임 스레드에서 직접 부릅니다(가상 호출 없음).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Navigation/NavPath.h"

namespace sw
{
    struct NavMeshState;
    struct SceneTransformWrite;

    class INavCrowd;
    class NavMeshAgentComponent;
    class SceneTeleportCursor;
    class StateIO;

    enum class NavMoveStatus : uint8;

    /**
     * @brief 다음 틱을 바꾸는 에이전트 상태 하나입니다 — 컴포넌트의 이동 결과 칸과 군중 바이트(`INavCrowd::writeAgentState`, 백엔드 몫)입니다.
     * @details 리플레이 키의 내비게이션 몫이 에이전트마다 싣는다(`SceneNavigationSubsystem::writeSimulationState`). 자리는 절대 좌표다 — 뜬 때와 되돌릴 때의 월드 원점이 다를 수 있다.
     */
    struct NavAgentSimulationState
    {
        float3         _destination{};
        float3         _agentPosition{};
        float3         _nextCorner{};
        float3         _linkStart{};
        float3         _linkEnd{};
        float3         _velocity{};
        float3         _desiredVelocity{};
        float32        _linkProgress{ 0.0f };
        uint32         _linkID{ 0 };
        vector<uint8>  _crowdBytes;     ///< 군중에 든 에이전트만 — 비면 되돌린 에이전트가 목적지에서 경로를 찾는다
        uint32         _crowdSlot{ 0 }; ///< 기록 쪽 군중 슬롯. 군중 바이트가 있을 때만 뜻이 있고, 되돌린 쪽이 같은 슬롯에 넣는다(`INavCrowd::addAgent`)
        vector<float3> _listRoutePoint; ///< 먼 경로(`NavStreamRoute`) — 중간 목표 너머의 대략 점
        float3         _routeTarget{};
        float3         _pendingWarp{}; ///< 다음 갱신이 할 순간이동의 자리(`_bWarpPending` 일 때만)
        NavMoveStatus  _moveStatus{};
        NavOutsideMove _outsideMove{ NavOutsideMove::None }; ///< 뜬 때 아직 군중이 받지 않은 바깥 이동(`Transform` 방식)
        bool           _bDestinationDirty{ false };          ///< 다음 갱신이 군중에 넣을 목적지 · 멈춤이 있다
        bool           _bWarpPending{ false };
        bool           _bHasDestination{ false };
        bool           _bOnNavMesh{ false };
        bool           _bOnOffMeshLink{ false };
        bool           _bRouteIntermediate{ false };
        bool           _bVirtualMove{ false };
        bool           _bVirtualOverLoaded{ false };

        void serializeState( StateIO& io );
    };

    /** @class NavAgentCrowdSync @brief 파일 머리말 참고. 상태가 없는 정적 함수 묶음입니다. */
    class SW_API NavAgentCrowdSync
    {
    public:
        /**
         * @brief 에이전트를 @p runtime 의 군중에 넣거나(처음) 요청 · 자리를 맞춥니다. 처음 넣을 때 @p listRuntime 에서 @p runtime 의 자리를 에이전트에 적습니다.
         */
        static void syncAgentIntoCrowd( NavMeshAgentComponent& agent, NavMeshState& runtime, const vector<unique_ptr<NavMeshState>>& listRuntime );
        /**
         * @brief 군중이 낸 자리 · 속도 · 상태를 에이전트에 쓰고, 방식에 따라 오브젝트를 옮기거나 컨트롤러에 속도를 넘깁니다.
         * @details 오브젝트의 자리(`Transform` 방식) · 몸 돌리기는 부모 없는 트랜스폼이면 @p inoutListWrite 에 한 건으로 붙인다(월드가 곧 로컬) — 부모가 있으면
         *          세터로 바로 쓴다(월드를 부모 기준으로 풀어야 한다). 목록을 적용한 뒤 `recordWrittenTransform` 을 불러야 다음 갱신이 자기 쓰기를 바깥 이동으로 보지 않는다.
         * @return 결과를 썼으면 true 입니다(군중에 에이전트 상태가 없으면 false — 그때는 쓴 번호도 적지 않는다).
         */
        [[nodiscard]] static bool writeAgentResult( NavMeshAgentComponent& agent, NavMeshState& runtime, float32 deltaTime, vector<SceneTransformWrite>& inoutListWrite );
        /**
         * @brief 에이전트 오브젝트를 @p position(로컬)으로 옮깁니다. 컨트롤러 방식은 속도를 0 으로 두고 순간이동하고, `Transform` 방식은 자리를 쓴다.
         * @details 부모 없는 트랜스폼은 @p inoutWrite 에 자리를 싣고(부른 쪽이 목록에 붙인다), 부모가 있으면 세터로 바로 쓴다. 군중 결과(링크 위)와 가상 이동이 같은 규칙을 쓴다.
         */
        static void writeAgentPosition( NavMeshAgentComponent& agent, const float3& position, SceneTransformWrite& inoutWrite );
        /** @brief 쓰기를 적용 · 펼친 뒤 자기 쓰기 뒤의 월드 변경 번호를 적습니다(`Transform` 방식만 — 다음 갱신의 순간이동 판정이 본다). */
        static void recordWrittenTransform( NavMeshAgentComponent& agent );

        /**
         * @brief 에이전트의 다음 틱을 바꾸는 상태를 @p outState 에 뜹니다.
         * @param pCrowd 에이전트가 든 군중(아직 들지 않았으면 nullptr — 군중 바이트가 빈다)
         */
        static void captureAgentState( const NavMeshAgentComponent& agent, const INavCrowd* pCrowd, NavAgentSimulationState& outState );
        /**
         * @brief `captureAgentState` 로 뜬 상태를 입힙니다. 컴포넌트 칸은 바로 입히고 군중 바이트는 다음 `syncAgentIntoCrowd` 가 군중에 넣은 직후 입힙니다(목적지를 다시 요청하지 않는다).
         * @details 군중에 든 에이전트면 부른 쪽이 먼저 군중에서 뺀다(`SceneNavigationSubsystem::releaseAgent`). 값 검사는 읽기(`NavAgentSimulationState::serializeState`)가 마쳤다.
         */
        static void applyAgentState( NavMeshAgentComponent& agent, NavAgentSimulationState&& state );

    private:
        /** @brief `Transform` 방식 에이전트의 바깥 이동을 가립니다. @p inoutCursor 는 읽히므로, 뜨기만 하는 쪽은 사본을 넘긴다. */
        static NavOutsideMove classifyOutsideMove( const NavMeshAgentComponent& agent, SceneTeleportCursor& inoutCursor );
    };
} // namespace sw
