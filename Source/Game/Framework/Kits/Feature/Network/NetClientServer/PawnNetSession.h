/**
 * @file PawnNetSession.h
 * @brief 서버 권위 폰 복제 컴포넌트가 함께 쓰는 넷 설정과 복제 세션입니다. 프레임 순서 · 틱 번호 · 바닥 틱 차이 · 복제 객체 싣기를 이 형식이 갖습니다.
 * @details 게임은 한 틱의 일(폰 걸음 · 상태 싣기)과 예측 규칙(상태 읽기 · 입력 · 시뮬레이션 · 적용)만 넘긴다. 누가 폰을 받는지 · 바닥 자세 · 늦은 시작 조건 · 자리 상한은 컴포넌트에 남는다.
 *          컴포넌트가 이것을 소유한다. 바탕 컴포넌트를 상속하는 꼴은 상태 형식이 템플릿 인자가 되는데 반사 형식은 템플릿을 받지 못한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Character/Hit/MeleeSweepHistory.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/InterestReplicationPolicy.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    struct SceneNetContext;
    struct PredictionSmootherDesc;

    template <typename TState, typename TInput>
    class ClientPawnPrediction;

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
        PROPERTY( DisplayName = "Interest Enter Radius", Min = 0.0, Units = m, Tooltip = "Pawns inside this radius of a client's pawn start replicating to it", Meta = "Shape=None" )
        float32 _interestEnterRadius{ 60.0f };
        PROPERTY( DisplayName = "Interest Leave Radius", Min = 0.0, Units = m, Tooltip = "They stop replicating once outside this radius (not smaller than the enter radius)", Meta = "Shape=None" )
        float32 _interestLeaveRadius{ 70.0f };

        float32                getTickDeltaTime() const { return _netTickInterval.toSecondsFloat32(); }
        PredictionSmootherDesc makeSmoothing() const;
    };

    /** @brief 폰 하나의 입력 틱 하나입니다. 클라이언트가 만들어 보내고 예측 기록에 두며, 서버가 꺼내 한 명령으로 돌립니다. */
    struct PawnNetInput
    {
        ControlIntent         _intent{};
        vector<MeleeHitClaim> _listClaim{};          ///< 이 입력에 실린 근접 맞음 주장(최대 `NetClientServerMessage::kMaxClaimsPerIntent`)
        uint32                _pawnNetObjectID{ 0 }; ///< 의도를 낸 폰의 복제 객체 id(폰이 하나인 게임은 0). 버튼 비트가 폰 스키마의 차례라 다른 폰의 것인지 가린다
        uint32                _inputTick{ 0 };       ///< 바닥 틱 차이를 더하면 이 명령을 푸는 바닥의 틱이다
    };

    /**
     * @class PawnNetSession
     * @brief 넷 링크의 역할로 세운 복제 서버(관심 영역 정책과 함께) 또는 복제 클라이언트와, 그 역할의 한 프레임 순서입니다.
     * @details 라우터 등록은 처리기보다 뒤에 선언해 먼저 풀린다. 역할은 등록이 선 뒤에만 정해진다. 프레임 함수는 틱 뒤 · 게임 스레드에서 부른다.
     */
    class SW_KIT_API PawnNetSession
    {
    public:
        /** @brief 클라이언트가 스냅샷에서 받을 형식 번호 @p snapshotTypes 와, 기믹 상태 조각의 첫 복제 객체 id · 타입을 받습니다. */
        PawnNetSession( const NetObjectTypeSet& snapshotTypes, uint32 firstGimmickNetObjectID, NetObjectTypeID gimmickTypeID );

        /**
         * @brief @p link 의 역할로 복제기를 세워 라우터에 겁니다. 틱 간격이 서버 틱의 정수 배수가 아니거나 복제기가 서지 않으면 이유를 알리고 역할 없음으로 남아 false 입니다.
         * @details 서버의 틱은 월드의 서버 시계에서 시작한다. 클라이언트의 입력 틱은 다시 시작해도 이어 센다 — 연결이 그대로인데 줄이면 서버의 입력 창이 낡은 틱으로 보고 버린다.
         */
        [[nodiscard]] bool start( const SceneNetContext& link, const PawnNetSettings& settings );
        /** @brief 라우터 등록을 풀고 역할을 내립니다. 바닥 틱 차이도 잊는다 — 다음 서버가 다시 정한다. */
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

        /** @brief 서버는 월드의 서버 시계에서 낸 시뮬레이션 틱, 클라이언트는 예측한 입력 틱입니다. */
        uint32 getTick() const { return _tick; }
        /** @brief 이 세션의 틱 하나가 월드의 서버 틱 몇 개인지입니다. */
        uint32 getStride() const { return _stride; }
        /** @brief 클라이언트 — 서버가 정해 준 바닥 틱 차이입니다. 소유자 상태를 받기 전에는 모른다. */
        const MovingPlatformTickOffset& getFloorTickOffset() const { return _floorTickOffset; }
        /** @brief 클라이언트 — 지금 입력 틱을 푸는 바닥 틱입니다. 서버가 아직 정하지 않았으면 없음입니다. */
        optional<int64> findFloorTick() const { return _floorTickOffset.findTick( _tick ); }
        /** @brief 바닥 틱 @p floorTick 의 바닥 시계 시각(초 — 시간 위치)입니다. 서버 · 예측 · 되감기 · 그리기가 이 식 하나로 바닥 자세를 묻는다. */
        float64 computeFloorTime( float64 floorTick ) const { return MovingPlatformTickOffset::toSeconds( floorTick, _stride ); }

        /** @brief 틱의 게임 시간을 모읍니다. 벽시계로 세면 고정 프레임 시간(결정적 실행)에서도 걸음 수가 실행마다 달라진다. */
        void addFrameSeconds( float32 seconds ) { _pendingFrameSeconds += seconds; }
        /** @brief 모은 게임 시간을 꺼내 비웁니다. 틱 뒤의 넷 프레임이 처음에 한 번 부른다 — 돌지 못한 프레임의 시간은 버려진다. */
        float32 takeFrameSeconds();

        /**
         * @brief 서버 프레임입니다. 입력 몫을 채우고, 월드의 서버 시계가 지난 틱마다 @p step() 을 부른 뒤 기믹 · 관심 영역 · 스냅샷을 마무리합니다.
         * @details @p step 은 폰마다 입력을 꺼내 걷고(`ServerPawnSlot::pollIntents`) 상태를 싣는다(`publishNetObject` · `publishOwnerState`). 틱을 연 뒤에 부르므로 보던 틱은 이 틱으로 잘린다.
         *          틱 번호를 따로 세지 않는다. 바닥의 자세도 같은 시계다.
         */
        template <typename TStep>
        void runServerFrame( GameObjectManager& manager, const SceneNetContext& link, float32 seconds, TStep&& step )
        {
            const uint32 presentTick = beginServerFrame( link, seconds );
            while ( _tick < presentTick )
            {
                ++_tick;
                _server.beginTick( _tick );
                step();
                finishServerTick( manager );
            }
        }
        /** @brief 서버 — 복제 객체 상태를 이 틱에 싣고 관심 영역의 자리를 @p position 으로 옮깁니다. 상태가 복제 범위 밖이면 이 틱은 싣지 않고 false 입니다. */
        template <typename TState>
        [[nodiscard]] bool publishNetObject( uint32 netObjectID, NetObjectTypeID typeID, const TState& state, const AbsolutePosition& position )
        {
            _interest.setNetObjectPosition( netObjectID, position );
            if ( ReplicatedLayout::writeFullBytes( state, _bytesScratch ) == false )
                return false;
            _server.setNetObject( netObjectID, typeID, _bytesScratch );
            return true;
        }
        /** @brief 서버 — 연결 @p connectionID 의 소유자 상태를 그 상태를 만든 마지막 입력 틱과 한 쌍으로 정합니다. 상태가 복제 범위 밖이면 오류를 남기고 보내지 않습니다. */
        template <typename TOwnerState>
        void publishOwnerState( int32 connectionID, uint32 inputTick, const TOwnerState& state )
        {
            if ( ReplicatedLayout::writeFullBytes( state, _bytesScratch ) )
                (void)_server.setOwnerState( connectionID, inputTick, _bytesScratch ); // 상태는 상한(작은 고정 크기) 안이다
            else
                reportOwnerStateOutOfRange( connectionID, inputTick );
        }

        /**
         * @brief 클라이언트 프레임입니다. 기믹 적용 → 고정 틱마다 예측 · 재조정 → 그리기 → 보던 시각 알림의 순서를 @p prediction 과 게임의 @p rules 로 돌립니다.
         * @details @p rules 가 내야 하는 것:
         *          - `using OwnerState` — 소유자 상태 형식. `_floorTickOffset` 칸이 있어야 한다.
         *          - `bool beginFrame()` — 예측할 몸을 잡고 발동을 모은다. false 면 이번 프레임은 예측하지 않는다.
         *          - `TState captureState()` · `void applyTick( before, input, current, correction )` — 몸의 상태를 읽고, 한 틱의 결과를 몸에 넣는다. correction 은 재조정이 옮긴 만큼이다.
         *          - `PawnNetInput takeInput( before )` — 이 틱에 보낼 입력(틱 번호는 세션이 적는다).
         *          - `TState simulate( state, input, CharacterMotionPass )` — 서버와 같은 한 틱.
         *          - `static float3 getPosition( state )` · `bool isClose( left, right )` — 재조정이 본다.
         *          - `TState applyOwnerState( ownerState )` — 새 소유자 상태의 나머지 칸을 쓰고 이동 상태를 돌려준다.
         *          - `void applyFrame()` — 틱 뒤에 자기 폰 · 남의 폰을 그린다.
         */
        template <typename TState, typename TRules>
        void runClientFrame( GameObjectManager& manager, float32 seconds, ClientPawnPrediction<TState, PawnNetInput>& prediction, TRules& rules )
        {
            applyGimmicks( manager );
            if ( rules.beginFrame() == false )
                return;
            const int32 tickCount = prediction.consumeTicks( seconds );
            prediction.updateSmoothing( seconds ); // 틱보다 먼저 줄인다 — 이 프레임의 새 보정까지 줄이면 그만큼 몸이 튀어 보인다
            for ( int32 tickIndex = 0; tickIndex < tickCount; ++tickIndex )
            {
                stepClient( manager, prediction, rules );
            }
            rules.applyFrame();
            publishViewTick( manager );
        }

    private:
        /** @brief 입력 몫을 채우고 월드의 서버 시계가 지난 이 세션의 틱을 돌려줍니다. */
        uint32 beginServerFrame( const SceneNetContext& link, float32 seconds );
        void   finishServerTick( GameObjectManager& manager );
        void   reportOwnerStateOutOfRange( int32 connectionID, uint32 inputTick ) const;

        /** @brief 새 스냅샷이면 기믹 상태 조각을 씬에 한 번 적용합니다. */
        void applyGimmicks( GameObjectManager& manager );
        /** @brief 입력 틱을 하나 올리고, 그 틱을 푸는 바닥의 서버 틱을 씬에 알립니다. 보이는 바닥도 예측과 같은 틱을 따른다. */
        void beginClientTick( const GameObjectManager& manager );
        void sendInput( const PawnNetInput& input );
        void reportPredictionGap( uint32 latestTick ) const;
        /** @brief 이번 프레임에 그린 시각을 알립니다. 다음 프레임의 입력은 이 화면을 보고 낸 것이라 발동에 이 값이 실린다. */
        void publishViewTick( const GameObjectManager& manager ) const;

        /** @brief 입력 틱 하나입니다. 보내고 바로 같은 함수로 예측한 뒤, 서버의 새 소유자 상태가 있으면 맞춘다. */
        template <typename TState, typename TRules>
        void stepClient( GameObjectManager& manager, ClientPawnPrediction<TState, PawnNetInput>& prediction, TRules& rules )
        {
            beginClientTick( manager );
            const TState before = rules.captureState();
            PawnNetInput input  = rules.takeInput( before );
            input._inputTick    = _tick;
            sendInput( input );
            TState current = rules.simulate( before, input, CharacterMotionPass::Live );
            if ( prediction.record( _tick, input, current ) == false )
                reportPredictionGap( prediction.getLatestTick() );

            const float3                predicted = TRules::getPosition( current );
            const NetOwnerState*        pOwner    = _client.findOwnerState();
            typename TRules::OwnerState ownerState;
            const bool                  bNewOwnerState = prediction.isNewOwnerState( pOwner ) && ReplicatedLayout::readFullBytes( pOwner->_buffer, ownerState );
            if ( bNewOwnerState )
            {
                _floorTickOffset = ownerState._floorTickOffset; // 다시 돌리기가 서버와 같은 바닥을 쓴다
                (void)prediction.reconcile(
                    pOwner->_inputTick, rules.applyOwnerState( ownerState ), current, &TRules::getPosition, [&rules]( const TState& state, const PawnNetInput& tickInput )
                { return rules.simulate( state, tickInput, CharacterMotionPass::Replay ); }, [&rules]( const TState& left, const TState& right )
                { return rules.isClose( left, right ); } );
            }
            rules.applyTick( before, input, current, TRules::getPosition( current ) - predicted );
        }

    private:
        ReplicationServer         _server;
        ReplicationClient         _client;
        InterestReplicationPolicy _interest;
        Subscription              _routerSubscription; ///< 라우터에 단 `_server` 또는 `_client` 의 등록(처리기보다 뒤에 선언 — 먼저 풀린다)
        vector<uint8>             _bytesScratch;       ///< 이번에 쓴 상태의 바이트(다시 쓴다)
        MovingPlatformTickOffset  _floorTickOffset;    ///< 클라이언트 — 서버가 정해 준 바닥 틱 차이
        float32                   _pendingFrameSeconds;
        uint32                    _stride;
        uint32                    _tick;
        uint32                    _firstGimmickNetObjectID;
        uint32                    _gimmickTick; ///< 기믹 상태를 마지막으로 적용한 스냅샷 틱
        NetObjectTypeID           _gimmickTypeID;
        NetSessionRole            _role;
    };
} // namespace sw
