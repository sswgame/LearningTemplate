/**
 * @file HideSeekNetSessionComponent.h
 * @brief 숨바꼭질의 서버 권위 여러 사람 플레이입니다. 같은 오브젝트의 `HideSeekComponent` 한 판을 복제합니다.
 * @details 처음 모은 참가자 차례(오브젝트 번호 차례)가 자리 번호이고, 판 도중에 반지름을 나가도 바뀌지 않습니다. 서버는 원격 입력을 `RemoteControllerComponent` 로 폰에 넣고, 클라이언트는 자기 자리의 폰을 조종하며
 *          판 규칙을 돌리지 않고 받은 상태를 적용합니다. 한 번뿐인 버튼은 신뢰 행동 메시지로, 누르고 있는 버튼은 입력으로 보냅니다. 사용자 맵 저장 · 불러오기는 서버의 로컬 저장소를 쓰므로 원격 입력에서 뺍니다.
 *
 *          클라이언트의 내 몸은 바로 움직이고(예측), 서버가 확인한 입력 차례(`HideSeekNetState::_inputAck`)의 내 자리가 서버 자리와 어긋날 때만 그 차이만큼 옮깁니다. 남의 몸은 받은 상태의 서버 틱 위에서
 *          화면 시계만큼 과거를 보간합니다(`NetRenderClock` · `InterpolationBuffer`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekNetState.h"

#include "Foundation/Network/Replication/ClientPrediction.h"
#include "Foundation/Network/Replication/InterpolationBuffer.h"
#include "Foundation/Network/Replication/NetClock.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HideSeekComponent;
    class PaintColorComponent;

    REFLECT( Category = "Network", DisplayName = "Hide And Seek Net Session", Tooltip = "Server-authoritative seats for the hide and seek match on the same object" )
    class SW_GAME_API HideSeekNetSessionComponent : public SeatNetSessionComponent
    {
    public:
        REFLECT_BODY();

        explicit HideSeekNetSessionComponent( GameObject& owner );
        ~HideSeekNetSessionComponent() override = default;

    protected:
        int32   getSeatCount() const override { return _seatCount; }
        void    updateServerGame( GameObjectManager& manager, SeatSessionServer& server ) override;
        void    writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes ) override;
        void    updateClientGame( GameObjectManager& manager, SeatSessionClient& client ) override;
        float32 computeVoiceGain( int32 /*speaker*/, int32 /*listener*/ ) const override { return 0.0f; }

    private:
        /** @brief 남의 몸 하나의 받은 표본입니다. */
        struct BodySample
        {
            float3  _position{ 0.0f, 0.0f, 0.0f };
            float32 _yaw{ 0.0f };
            uint32  _jumpCount{ 0 }; ///< 순간 이동(큰 거리)마다 올린다 — 값이 다른 표본 사이는 잇지 않는다
        };
        /** @brief 자리 하나의 보간 상태입니다. */
        struct RemoteBody
        {
            InterpolationBuffer<BodySample> _buffer{};
            BodySample                      _newest{};
            bool                            _bSampled{ false };
        };

        /** @brief 자리 @p seat 의 입력을 그 참가자 폰의 원격 조종자에 넣습니다. 사람이 없으면 조종자를 거둡니다. */
        void driveRemoteSeat( GameObjectManager& manager, SeatSessionServer& server, int32 seat );
        /** @brief 새로 보이는 참가자를 자리 명단 뒤에 붙입니다. 빼지 않습니다. */
        void updateRoster( const HideSeekComponent& game );
        /** @brief 자리 @p seat 의 참가자입니다. 없으면 nullptr 입니다. */
        GameObject* findSeatPlayer( GameObjectManager& manager, size_t seat ) const;
        /** @brief 참가자 · 복제의 붓칠과 놓은 소품 목록 레코드를 냅니다. */
        void publishRecords( GameObjectManager& manager, const HideSeekComponent& game, SeatSessionServer& server );
        /** @brief 붓칠 레코드 키 @p key 가 가리키는 몸의 색 컴포넌트입니다. 아직 없으면 nullptr 입니다. */
        PaintColorComponent* findPaintTarget( GameObjectManager& manager, uint32 key ) const;
        void                 applyState( GameObjectManager& manager, HideSeekComponent& game, const HideSeekNetState& state, int32 localSeat );
        /** @brief 클라이언트: 입력 @p sequence 를 낸 프레임의 내 몸 자리를 예측 기록에 남깁니다. */
        void recordPrediction( const GameObject& player, uint32 sequence );
        /** @brief 클라이언트: 서버가 입력 @p inputAck 까지 든 내 몸 자리 @p served 를 받았습니다. 그 입력 때의 예측과 어긋나면 차이만큼 옮깁니다. */
        void reconcileLocal( GameObject& player, const float3& served, uint32 inputAck );
        /** @brief 클라이언트: 남의 몸을 화면 시계의 틱에 맞춰 놓습니다(프레임마다). */
        void placeRemoteBodies( GameObjectManager& manager, int32 localSeat );

    private:
        PROPERTY( Category = "Network", DisplayName = "Seat Count", Min = 2, Max = 16 )
        int32 _seatCount{ 4 };

        PROPERTY( Transient )
        vector<uint64> _listRoster{}; ///< 자리 번호 → 참가자 오브젝트 번호
        // 서버: 자리마다 받은 버튼 행동(비트), 보낸 의도 번호, 조종자를 세운 연결 + 1(0 은 없음)입니다.
        PROPERTY( Transient )
        vector<uint32> _listPendingButton{};
        PROPERTY( Transient )
        vector<uint32> _listIntentTick{};
        PROPERTY( Transient )
        vector<int32> _listConnectionKey{};
        // 클라이언트: 받은 붓칠 레코드입니다. 몸(복제)이 레코드보다 늦게 생길 수 있어 들고 있다가 겁니다.
        PROPERTY( Transient )
        vector<SeatRecord> _listPaintRecord{};
        PROPERTY( Transient )
        uint32 _inputTick{ 0 }; ///< 클라이언트: 행동을 보낸 마지막 조종 틱
        // 서버: 자리마다 원격 조종자에 넣은 입력 차례와, 지금 몸 자리에 이미 든 입력 차례입니다.
        PROPERTY( Transient )
        vector<uint32> _listQueuedInput{};
        PROPERTY( Transient )
        vector<uint32> _listAppliedInput{};
        // 클라이언트: 내 몸의 예측 기록과 남의 몸의 보간입니다.
        PROPERTY( Transient )
        ClientPrediction<float3, float3> _prediction{}; ///< 키는 입력 차례, 입력 칸은 그 프레임의 걸음
        PROPERTY( Transient )
        float3 _predictedPosition{ 0.0f, 0.0f, 0.0f };
        PROPERTY( Transient )
        uint32 _predictedSequence{ 0 };
        PROPERTY( Transient )
        vector<RemoteBody> _listRemoteBody{};
        PROPERTY( Transient )
        NetRenderClock _renderClock{};
    };
} // namespace sw
