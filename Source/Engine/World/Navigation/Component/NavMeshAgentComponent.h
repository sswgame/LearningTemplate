/**
 * @file NavMeshAgentComponent.h
 * @brief 내비메시 위를 걷는 에이전트 — 목적지 → 경로 → 군중 조향(이웃 회피)으로 오브젝트를 옮기거나, 같은 오브젝트의 캐릭터 컨트롤러에 원하는 속도를 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Navigation/INavMover.h"
#include "Engine/World/Navigation/NavPath.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 군중이 정한 속도를 누가 쓰는가입니다(유니티 `NavMeshAgent.updatePosition` 의 자리를 하나의 선택으로). */
    ENUM()
    enum class NavAgentDriveMode : uint8
    {
        Transform = 0,       ///< 이 컴포넌트가 오브젝트 자리를 옮긴다
        CharacterController, ///< 같은 오브젝트의 캐릭터 컨트롤러에 원하는 속도를 넘긴다 — 벽 · 턱 · 경사는 물리가 맡는다
        SteerOnly,           ///< 아무것도 움직이지 않는다 — 속도(`getVelocity`)만 낸다. AI 조종자가 그것을 의도로 바꾸고 폰 이동이 움직인다(빙의)
    };
} // namespace sw

namespace sw
{
    struct NavAgentTypeDef;
    struct WorldOrigin;

    class NavMeshAgentComponent;
    class SceneNavigationSubsystem;

    /** @brief 에이전트를 공통 이동 창구(`INavMover`)로 보이는 묶음입니다. 컴포넌트가 하나 들고 `getMover` 로 내줍니다. */
    class SW_API NavMeshAgentMover final : public INavMover
    {
    public:
        explicit NavMeshAgentMover( NavMeshAgentComponent& agent )
            : _agent{ agent }
        {
        }

        [[nodiscard]] bool moveTo( const float3& destination ) override;
        void               stopMoving() override;
        NavMoveStatus      getMoveStatus() const override;
        float3             getMoveVelocity() const override;
        float3             getMovePosition() const override;

    private:
        NavMeshAgentComponent& _agent;
    };
} // namespace sw

namespace sw
{
    /**
     * @class NavMeshAgentComponent
     * @brief 유니티 `NavMeshAgent` · 언리얼 `UCrowdFollowingComponent` 의 자리입니다. 씬의 내비게이션(`SceneNavigationSubsystem`)에 등록되고, 그것이 틱마다
     *        에이전트 종류의 군중(DetourCrowd)을 한 번에 진행합니다 — 이 컴포넌트는 스스로 틱하지 않습니다.
     * @details 요청(`setDestination` · `stop` · `warp`)은 이 오브젝트의 틱(병렬 워커)에서 불러도 됩니다 — 적어 두었다가 다음 내비게이션 갱신
     *          (그 프레임의 PrePhysics · DuringPhysics 틱 뒤, 애니메이션 · 물리 앞)에 군중에 넣습니다. 경로 찾기 · 조향(군중 진행)은 워커에서 애니메이션과 겹쳐 돌고,
     *          상태 · 속도 · 자리는 물리 앞(`FlushPostAnimation` 단계 앞)에 써 둔 것을 읽습니다 — 같은 프레임의 물리 · PostPhysics 틱이 그 값을 봅니다.
     *
     *          움직이는 쪽은 `_driveMode` 하나가 정합니다. `Transform` 이면 이 컴포넌트가 오브젝트 자리를 직접 옮기고(바깥이 멀리 옮기면 순간이동으로 본다),
     *          `CharacterController` 면 군중이 원한 속도를 같은 오브젝트의 컨트롤러에 넘기고(`setMoveVelocity`) 컨트롤러가 실제로 간 자리를 다음 갱신에서
     *          받습니다. `SteerOnly` 면 아무것도 옮기지 않고 속도만 내며, 바깥(폰 이동)이 옮긴 자리를 다음 갱신에서 받습니다 — 플레이어와 NPC 가 같은
     *          이동 컴포넌트로 걷는 길입니다(언리얼 `RequestDirectMove` · 유니티 "에이전트로 조향 · 컨트롤러로 이동"). 진행 방향으로 몸을 돌리는 것은
     *          `_bUpdateRotation` 입니다.
     *
     *          자리는 모두 로컬 월드(오브젝트와 같은 원점 기준)입니다. 내비메시 · 군중은 절대 자리라 주고받는 곳에서만 옮긴다(`WorldOrigin`).
     */
    REFLECT( Category = "Navigation", DisplayName = "NavMesh Agent", Tooltip = "Walks the navmesh to a destination with crowd avoidance; drives the transform or a character controller", Meta = "Icon=Navigation, IconColor=Navigation" )
    class SW_API NavMeshAgentComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit NavMeshAgentComponent( GameObject& owner );
        ~NavMeshAgentComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 몸 · 움직임 값이 바뀌었을 수 있어 다음 내비게이션 갱신이 군중 값을 다시 넣습니다(인스펙터 편집 포함). */
        void onPropertyChanged( hashed_string propertyName ) override;

        /** @brief 풀 반환: 목적지를 지우고 멈춥니다(속도 0). 자리는 꺼낸 쪽이 `warp` 로 정합니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;
        /** @brief 목적지를 겁니다(다음 내비게이션 갱신에 든다). 이 오브젝트의 틱에서 불러도 됩니다. */
        void setDestination( const float3& destination );
        /** @brief 목적지를 지우고 멈춥니다. */
        void stop();
        /** @brief 순간이동합니다(경로를 버린다). */
        void warp( const float3& position );

        /** @brief 지금 상태입니다(마지막 내비게이션 갱신). */
        FUNCTION( Watch = "Nav.AgentStatus", Tooltip = "Move status of the target's navmesh agent: Idle, Moving, Arrived or Failed" )
        NavMoveStatus getMoveStatus() const { return _moveStatus; }
        /** @brief 목적지를 걸어 두었으면(요청 대기 포함) true 입니다. */
        bool          hasDestination() const { return _bHasDestination == SW_TRUE; }
        const float3& getDestination() const { return _destination; }
        /** @brief 군중이 낸 실제 속도입니다. */
        const float3& getVelocity() const { return _velocity; }
        /** @brief 회피 전 경로가 원한 속도입니다. */
        const float3& getDesiredVelocity() const { return _desiredVelocity; }
        /** @brief 군중 안의 자리(발)입니다. 등록 전이면 오브젝트 자리입니다. */
        const float3& getAgentPosition() const { return _agentPosition; }
        /** @brief 상태 해시에 군중 자리 · 실제 속도 · 이동 상태를 접습니다. */
        void foldStateHash( Hasher& inoutBuilder ) const override;
        /** @brief 걸어 둔 목적지(절대 자리)입니다. 경로 · 군중 자리 · 속도는 목적지와 트랜스폼에서 다시 선다. */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 다음 모퉁이입니다. */
        const float3& getNextCorner() const { return _nextCorner; }
        /** @brief 군중에 들어가 내비메시 위에 있으면 true 입니다. */
        bool isOnNavMesh() const { return _bOnNavMesh == SW_TRUE; }
        /**
         * @brief 오프 메시 링크(`NavMeshLinkComponent`)를 건너는 중이면 true 입니다(마지막 내비게이션 갱신). 애니메이션이 사다리 · 점프 동작으로 바꾸는 신호입니다.
         * @details 건너는 동안 군중이 위치를 링크를 따라 옮긴다. `Transform` 은 오브젝트를, `CharacterController` 는 컨트롤러를 그 위치로 옮기고(물리 이동 대신),
         *          `SteerOnly` 는 링크를 따라가는 속도를 낸다. 언리얼 `UNavLinkCustomComponent` 의 도착 알림 · 유니티 `NavMeshAgent.isOnOffMeshLink` 에 해당합니다.
         */
        bool isOnOffMeshLink() const { return _bOnOffMeshLink == SW_TRUE; }
        /** @brief 건너는 링크의 두 끝 · 진행률(0..1) · 번호입니다. `isOnOffMeshLink` 일 때만 뜻이 있습니다. */
        const NavLinkTraversal& getOffMeshLinkTraversal() const { return _linkTraversal; }
        /** @brief 건너는 링크의 종류 이름(`NavMeshLinkComponent::getLinkType`, 예: `Ladder`)입니다. 링크 컴포넌트를 찾지 못했으면 빈 이름입니다. */
        const hashed_string& getOffMeshLinkType() const { return _linkType; }
        /** @brief 공통 이동 창구입니다. */
        INavMover& getMover() { return _mover; }
        /** @brief 자기 오브젝트가 링크를 넘었으면 멈춥니다 — 목적지는 떠난 쪽 세계의 자리다. 다음 목적지는 조종자가 새로 정한다. */
        void onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& /*link*/ ) override
        {
            if ( &traveler == &getOwner() )
                _mover.stopMoving();
        }

        // 스트리밍 월드의 먼 경로(`NavStreamRoute`) — 목적지 쪽 타일이 아직 오르지 않았을 때.
        /** @brief 군중이 목적지 대신 앞선 타일 가장자리의 중간 목표(`getRouteTarget`)로 가는 중이면 true 입니다. */
        bool isFollowingCoarseRoute() const { return _bRouteIntermediate == SW_TRUE; }
        /** @brief 내려간 타일 위를 대략 그래프로 가상 이동하는 중이면 true 입니다(군중 · 충돌 없음). */
        bool isInVirtualMove() const { return _bVirtualMove == SW_TRUE; }
        /** @brief 군중에 건 중간 목표입니다. `isFollowingCoarseRoute` 일 때만 뜻이 있습니다. */
        const float3& getRouteTarget() const { return _routeTarget; }
        /** @brief 중간 목표 너머의 대략 점(클러스터 중심들 · 마지막은 목적지)입니다. 가상 이동은 이것을 따라간다. */
        const vector<float3>& getCoarseRoutePoints() const { return _listRoutePoint; }

        const hashed_string& getAgentType() const { return _agentType; }
        void                 setAgentType( const hashed_string& agentType ) { _agentType = agentType; }
        float32              getMaxSpeed() const { return _maxSpeed; }
        void                 setMaxSpeed( float32 maxSpeed );
        float32              getStoppingDistance() const { return _stoppingDistance; }
        void                 setStoppingDistance( float32 distance ) { _stoppingDistance = distance; }
        float32              getRadius() const { return _radius; }
        void                 setRadius( float32 radius );
        NavAgentDriveMode    getDriveMode() const { return _driveMode; }
        void                 setDriveMode( NavAgentDriveMode driveMode ) { _driveMode = driveMode; }
        /** @brief 군중에 넘기는 몸 · 움직임 값입니다. 반지름이 0 이면 @p type 의 반지름을 쓰고, 높이와 이웃 · 지름길 범위도 정한 반지름에서 함께 채웁니다. */
        NavCrowdAgentParams makeCrowdParams( const NavAgentTypeDef& type ) const;

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        friend class NavAgentCrowdSync;
        friend class NavDebugView;
        friend class NavStreamRoute;
        friend class SceneNavigationSubsystem;

        /** @brief 이 에이전트의 자리(로컬)가 기준한 월드 원점입니다 — 군중 · 내비메시(절대)와 주고받을 때 쓴다(`NavAgentCrowdSync` · `NavStreamRoute`). */
        const WorldOrigin& getWorldOrigin() const;
        /** @brief 월드 원점이 옮겨졌습니다 — 든 자리(모두 로컬)를 같은 만큼 옮깁니다. */
        void shiftOrigin( const float3& delta );
        /** @brief 키 복원 뒤 군중에 다시 넣는 차례입니다. 기록 쪽 슬롯 번호이고, 슬롯이 없으면(키에 없거나 이미 넣었다) 맨 뒤다. */
        uint32 computeCrowdRestoreOrder() const
        {
            return _pendingCrowdSlot != NavCrowdAgentID{} ? static_cast<uint32>( _pendingCrowdSlot.getValue() ) : constant::invalid_index::kUint32;
        }

    private:
        PROPERTY( Category = "Agent", DisplayName = "Agent Type", Tooltip = "Navmesh agent kind from the navigation settings (empty = default)" )
        hashed_string _agentType{};
        PROPERTY( Category = "Agent", Min = 0.0, Tooltip = "Top speed", Units = "m/s" )
        float32 _maxSpeed{ 3.5f };
        PROPERTY( Category = "Agent", Min = 0.0, Tooltip = "How fast the speed changes", Units = "m/s2" )
        float32 _maxAcceleration{ 10.0f };
        PROPERTY( Category = "Agent", Min = 0.0, Tooltip = "Arrives and stops inside this distance of the destination", Units = m )
        float32 _stoppingDistance{ 0.3f };
        PROPERTY( Category = "Agent", Min = 0.0, Tooltip = "Body radius used for avoidance (0 = the agent type's)", Units = m )
        float32 _radius{ 0.0f };
        PROPERTY( Category = "Avoidance", Min = 0.0, Tooltip = "How hard agents push apart" )
        float32 _separationWeight{ 2.0f };
        PROPERTY( Category = "Avoidance", Tooltip = "Sampling effort of the velocity obstacle avoidance" )
        NavAvoidanceQuality _avoidanceQuality{ NavAvoidanceQuality::Medium };
        PROPERTY( Category = "Movement", Min = 0.0, Tooltip = "How fast the body turns to face its velocity", Units = "rad/s" )
        float32 _turnRate{ 8.0f };
        PROPERTY( Category = "Movement", DisplayName = "Drive Mode", Tooltip = "Who uses the crowd velocity: this agent moves the transform, the character controller, or nothing (steer only - a controller turns it into intent)" )
        NavAgentDriveMode _driveMode{ NavAgentDriveMode::Transform };

        PROPERTY( Transient )
        NavMeshAgentMover         _mover;
        SceneNavigationSubsystem* _pSceneNavigation; ///< 등록한 씬의 내비게이션(등록 동안)
        PROPERTY( CustomState )
        float3 _destination;
        PROPERTY( Transient )
        float3 _pendingWarp;
        PROPERTY( Transient )
        float3 _velocity;
        PROPERTY( Transient )
        float3 _desiredVelocity;
        PROPERTY( Transient )
        float3 _agentPosition;
        PROPERTY( Transient )
        float3 _nextCorner;
        PROPERTY( Transient )
        float3 _writtenPosition; ///< 마지막으로 오브젝트에 쓴 자리(바깥의 순간이동 판정)
        PROPERTY( Transient )
        NavLinkTraversal _linkTraversal; ///< 건너는 오프 메시 링크(`_bOnOffMeshLink`)
        PROPERTY( Transient )
        hashed_string _linkType; ///< 건너는 링크의 종류 이름
        PROPERTY( Transient )
        vector<float3> _listRoutePoint; ///< 먼 경로 — 중간 목표 너머의 대략 점(`NavStreamRoute`)
        PROPERTY( Transient )
        float3 _routeTarget; ///< 먼 경로 — 군중에 건 중간 목표
        PROPERTY( Transient )
        vector<uint8> _pendingCrowdState; ///< 키 복원이 준 군중 상태 — 다음 갱신이 군중에 넣은 직후 입힌다(`NavAgentCrowdSync::applyAgentState`)
        PROPERTY( Transient )
        NavCrowdAgentID _crowdAgentID;
        PROPERTY( Transient )
        NavCrowdAgentID _pendingCrowdSlot; ///< 키 복원이 준 기록 쪽 군중 슬롯. 다음 갱신이 이 슬롯에 다시 넣는다(`NavAgentCrowdSync::syncAgentIntoCrowd`)
        PROPERTY( Transient )
        uint32       _navIndex;        ///< `SceneNavigationSubsystem` 의 목록 자리
        Subscription _navRegistration; ///< `SceneNavigationSubsystem` 등록 구독(`onRegister` 가 받고 `onUnregister` 가 놓는다)
        PROPERTY( Transient )
        uint32 _crowdIndex; ///< 든 군중(에이전트 종류) 자리
        PROPERTY( Transient )
        SceneTeleportCursor _teleport; ///< 바깥이 순간이동시켰는지 읽는 자리(`Transform`)
        PROPERTY( Transient )
        uint32 _writtenTransformVersion; ///< 마지막으로 오브젝트에 쓴 뒤의 월드 변경 번호 — 같으면 바깥이 옮기지 않았다(거리 판정을 건너뜀)
        PROPERTY( Transient )
        uint32 _routeRevision; ///< 먼 경로를 계획한 때의 내비메시 판 번호(바뀌면 타일이 오르내렸다 — 다시 계획)
        PROPERTY( Transient )
        uint32 _routeReplanCount; ///< 먼 경로의 중간 목표 · 가상 이동을 새로 정한 수(누적, 진단 — getter 없이 반사로 읽는다)
        PROPERTY( Transient )
        NavMoveStatus _moveStatus;
        PROPERTY( Transient )
        NavOutsideMove _pendingOutsideMove; ///< 키 복원이 준, 뜬 때 아직 받지 않은 바깥 이동(`Transform`) — 군중 상태를 입힌 갱신이 받는다
        PROPERTY( CustomState )
        uint8 _bHasDestination : 1;
        PROPERTY( Transient )
        uint8 _bDestinationDirty : 1; ///< 다음 갱신에 군중에 넣을 목적지 · 멈춤
        PROPERTY( Transient )
        uint8 _bWarpPending : 1;
        PROPERTY( Transient )
        uint8 _bOnNavMesh : 1;
        PROPERTY( Transient )
        uint8 _bHasWritten : 1;
        PROPERTY( Transient )
        uint8 _bParamsDirty : 1;
        PROPERTY( Transient )
        uint8 _bOnOffMeshLink : 1;
        PROPERTY( Transient )
        uint8 _bRouteIntermediate : 1; ///< 군중 목표가 목적지가 아니라 중간 목표다(`NavStreamRoute`)
        PROPERTY( Transient )
        uint8 _bVirtualMove : 1; ///< 내려간 타일 위를 가상 이동한다(`NavStreamRoute`)
        PROPERTY( Transient )
        uint8 _bVirtualOverLoaded : 1; ///< 가상 이동이 지난 갱신에 오른 타일 위였다(새로 든 것을 알아본다)
        PROPERTY( Category = "Movement", Tooltip = "Turns the object to face its velocity" )
        uint8                  _bUpdateRotation : 1;
        [[maybe_unused]] uint8 _reserved        : 5;
    };
} // namespace sw
