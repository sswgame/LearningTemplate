/**
 * @file SeatPawnReplica.h
 * @brief 자리(`SeatSession`) 넷 게임의 폰 입력 · 예측 · 보간입니다. 서버는 `SeatPawnFeed` 로 받은 입력을 원격 조종자에 넣고, 클라이언트는 `SeatPawnReplica` 로 내 폰의 입력을 보내고 몸을 놓습니다.
 * @details 언리얼 `CharacterMovementComponent` 의 `ServerMove` · 보정과 시뮬레이트 프록시 보간이 맡는 일이다. 어느 몸이 어느 자리인지와 무엇을 상태에 싣는지는 게임의 `SeatNetSessionComponent` 파생이 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

#include "Foundation/Network/Replication/ClientPrediction.h"
#include "Foundation/Network/Replication/InterpolationBuffer.h"
#include "Foundation/Network/Replication/NetClock.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class PawnComponent;
    class RemoteControllerComponent;

    /** @brief 서버: 자리마다 받은 버튼 행동과 원격 조종자에 넣은 입력 차례입니다. */
    class SW_GAME_API SeatPawnFeed
    {
    public:
        SeatPawnFeed() = default;

        /** @brief 이번 갱신에 받은 행동을 자리마다 모으고 의도 번호를 올립니다. 호스트 자리(0)와 @p seatCount 밖 자리 · 버튼은 버립니다. */
        void beginUpdate( const vector<SeatAction>& listAction, int32 seatCount );
        /**
         * @brief 자리 @p seat 의 입력 @p pInput 을 원격 조종자에 넣습니다. 셋 중 하나라도 없으면 그 자리의 행동은 버립니다.
         * @param blockedMask 원격 입력에서 빼는 폰 버튼 비트입니다.
         */
        void driveSeat( int32 seat, RemoteControllerComponent* pController, const PawnComponent* pPawn, const SeatInput* pInput, uint32 blockedMask );
        /** @brief 지금 몸 자리에 이미 든 입력 차례입니다(지난 갱신에 넣은 것). 없으면 0 입니다. */
        uint32 getAppliedInput( int32 seat ) const;

    private:
        vector<uint32> _listPendingButton{};
        vector<uint32> _listQueuedInput{};
        vector<uint32> _listAppliedInput{};
        uint32         _intentTick{ 0 }; ///< 갱신마다 하나 — 조종자가 바뀌거나 자리를 옮겨도 뒤로 가지 않는다
    };

    /** @brief 클라이언트: 내 몸의 예측 보정과 남의 몸의 보간입니다. */
    REFLECT()
    struct SW_GAME_API SeatPawnReplica
    {
        REFLECT_BODY();

    public:
        /** @brief 내 폰의 이번 프레임 입력을 보내고 예측을 기록합니다. 누른 순간은 조종 틱마다 한 번만 신뢰 행동으로 보냅니다. */
        void sendLocal( const GameObjectManager& manager, SeatSessionClient& client, GameObject& body, const PawnComponent& pawn );
        /** @brief 새 상태의 서버 틱입니다. 줄었으면 새 월드라 남의 몸 표본을 비웁니다. 낡은 상태는 순번으로 이미 버린 뒤입니다. */
        void observeState( GameObjectManager& manager, uint32 serverTick );
        /** @brief 서버가 입력 @p inputAck 까지 든 내 몸 자리 @p served 를 받았습니다. 그 입력 때의 예측과 어긋나면 차이만큼 옮깁니다. */
        void reconcileLocal( GameObject& body, const float3& served, uint32 inputAck );
        /** @brief 남의 몸 @p slot 의 받은 표본입니다. */
        void observeRemote( size_t slot, uint32 serverTick, const float3& position, float32 yaw );
        /** @brief 이번 프레임에 그릴 서버 틱을 정합니다. `placeRemote` 앞에 프레임마다 한 번 부릅니다. */
        void advanceClock( GameObjectManager& manager );
        /** @brief 표본이 있으면 @p body 를 그리는 틱의 자리 · 요에 놓습니다. 이동기가 있는 몸은 물리 걸음을 끕니다. */
        void placeRemote( size_t slot, GameObject& body );

    private:
        /** @brief 남의 몸 하나의 받은 표본입니다. */
        struct BodySample
        {
            float3  _position{ 0.0f, 0.0f, 0.0f };
            float32 _yaw{ 0.0f };
            uint32  _jumpCount{ 0 }; ///< 순간 이동(큰 거리)마다 올린다 — 값이 다른 표본 사이는 잇지 않는다
        };
        /** @brief 몸 하나의 보간 상태입니다. */
        struct RemoteBody
        {
            InterpolationBuffer<BodySample> _buffer{};
            BodySample                      _newest{};
            bool                            _bSampled{ false };
        };

        void recordPrediction( const GameObject& body, uint32 sequence );

    private:
        PROPERTY( Transient )
        ClientPrediction<float3, float3> _prediction{}; ///< 키는 입력 차례, 입력 칸은 그 프레임의 걸음
        PROPERTY( Transient )
        vector<RemoteBody> _listRemoteBody{};
        PROPERTY( Transient )
        NetRenderClock _renderClock{};
        PROPERTY( Transient )
        float3 _predictedPosition{ 0.0f, 0.0f, 0.0f };
        PROPERTY( Transient )
        float64 _renderTick{ 0.0 };
        PROPERTY( Transient )
        uint32 _predictedSequence{ 0 };
        PROPERTY( Transient )
        uint32 _inputTick{ 0 }; ///< 행동을 보낸 마지막 조종 틱
    };
} // namespace sw
