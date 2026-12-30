/**
 * @file PawnNetSession.h
 * @brief 서버 권위 폰 복제 컴포넌트가 함께 쓰는 넷 설정과 복제 세션입니다.
 * @details 폰 복제 컴포넌트마다 같은 설정 일곱 칸 · 같은 복제기 셋 · 같은 시작 차례를 따로 적지 않게 모았다. 늦은 시작 조건 · 자리 상한 · 로그 id 는 컴포넌트에 남는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Time/Duration.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/InterestReplicationPolicy.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    struct SceneNetContext;
    struct PredictionSmootherDesc;

    /** @brief 폰 복제의 저작 설정입니다(고정 틱 · 보정 녹이기 · 재조정 허용 · 관심 영역). */
    REFLECT()
    struct SW_KIT_API PawnNetSettings
    {
        REFLECT_BODY();
        PROPERTY( DisplayName = "Tick Interval", Min = 0.001, Tooltip = "Fixed step of the networked movement; the server simulation and the client prediction use the same step", Units = s )
        Duration _netTickInterval{ Duration::fromSeconds( 1.0 / 30.0 ) };
        PROPERTY( DisplayName = "Smoothing Half Life", Min = 0.001, Tooltip = "Time for half of a prediction correction to fade out on screen", Units = s )
        Duration _smoothingHalfLife{ Duration::fromMilliseconds( 50 ) };
        PROPERTY( DisplayName = "Smoothing Snap Distance", Min = 0.001, Units = m, Tooltip = "Corrections larger than this are applied at once instead of fading (teleport)" )
        float32 _smoothingSnapDistance{ 2.0f };
        PROPERTY( DisplayName = "Reconcile Tolerance", Min = 0.0, Units = m, Tooltip = "Predicted and server positions closer than this count as the same" )
        float32 _reconcileTolerance{ 0.01f };
        PROPERTY( DisplayName = "Interest Cell Size", Min = 0.001, Units = m, Tooltip = "Cell size of the server's interest grid" )
        float32 _interestCellSize{ 16.0f };
        PROPERTY( DisplayName = "Interest Enter Radius", Min = 0.0, Units = m, Tooltip = "Pawns inside this radius of a client's pawn start replicating to it" )
        float32 _interestEnterRadius{ 60.0f };
        PROPERTY( DisplayName = "Interest Leave Radius", Min = 0.0, Units = m, Tooltip = "They stop replicating once outside this radius (not smaller than the enter radius)" )
        float32 _interestLeaveRadius{ 70.0f };

        float32                getTickDeltaTime() const { return _netTickInterval.toSecondsFloat32(); }
        PredictionSmootherDesc makeSmoothing() const;
    };

    /**
     * @class PawnNetSession
     * @brief 넷 링크의 역할로 세운 복제 서버(관심 영역 정책과 함께) 또는 복제 클라이언트와 그 라우터 등록입니다.
     * @details 라우터 등록은 처리기보다 뒤에 선언해 먼저 풀린다. 역할은 등록이 선 뒤에만 정해진다.
     */
    class SW_KIT_API PawnNetSession
    {
    public:
        /** @brief 클라이언트가 스냅샷에서 받을 형식 번호 @p snapshotTypes 를 받습니다. */
        explicit PawnNetSession( const NetObjectTypeSet& snapshotTypes );

        /** @brief @p link 의 역할로 복제기를 세워 라우터에 겁니다. 실패하면 역할 없음으로 남고 false 입니다(이유는 복제기가 알린다). */
        [[nodiscard]] bool start( const SceneNetContext& link, const PawnNetSettings& settings );
        /** @brief 라우터 등록을 풀고 역할을 내립니다. */
        void stop();

        /** @brief 역할이 있는데 라우터 등록이 풀렸으면(세션이 닫힘) true 입니다. */
        bool                       isLinkLost() const { return _role != NetSessionRole::None && _routerSubscription.isActive() == false; }
        NetSessionRole             getRole() const { return _role; }
        bool                       isServer() const { return _role == NetSessionRole::Server; }
        bool                       isClient() const { return _role == NetSessionRole::Client; }
        ReplicationServer&         getServer() { return _server; }
        ReplicationClient&         getClient() { return _client; }
        const ReplicationClient&   getClient() const { return _client; }
        InterestReplicationPolicy& getInterest() { return _interest; }

        /** @brief 클라이언트 — 새 스냅샷이면 기믹 상태 조각(번호 @p firstNetObjectID 부터, 타입 @p typeID)을 씬에 한 번 적용합니다. */
        void applyGimmicks( GameObjectManager& manager, uint32 firstNetObjectID, NetObjectTypeID typeID );

    private:
        ReplicationServer         _server;
        ReplicationClient         _client;
        InterestReplicationPolicy _interest;
        Subscription              _routerSubscription; ///< 라우터에 단 `_server` 또는 `_client` 의 등록(처리기보다 뒤에 선언 — 먼저 풀린다)
        NetSessionRole            _role;
        uint32                    _gimmickTick; ///< 기믹 상태를 마지막으로 적용한 스냅샷 틱
    };
} // namespace sw
