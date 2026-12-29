/**
 * @file HideSeekNetSessionComponent.h
 * @brief 숨바꼭질의 서버 권위 여러 사람 플레이입니다. 같은 오브젝트의 `HideSeekComponent` 한 판을 복제합니다.
 * @details 처음 모은 참가자 차례(오브젝트 번호 차례)가 자리 번호이고, 판 도중에 반지름을 나가도 바뀌지 않습니다. 서버는 원격 입력을 `RemoteControllerComponent` 로 폰에 넣고, 클라이언트는 자기 자리의 폰을 조종하며
 *          판 규칙을 돌리지 않고 받은 상태를 적용합니다. 한 번뿐인 버튼은 신뢰 행동 메시지로, 누르고 있는 버튼은 입력으로 보냅니다. 사용자 맵 저장 · 불러오기는 서버의 로컬 저장소를 쓰므로 원격 입력에서 뺍니다.
 *
 *          클라이언트의 내 몸은 바로 움직이고(예측), 서버가 확인한 입력 차례(`HideSeekNetState::_inputAck`)의 내 자리가 서버 자리와 어긋날 때만 그 차이만큼 옮깁니다. 남의 몸은 받은 상태의 서버 틱 위에서
 *          화면 시계만큼 과거를 보간합니다. 입력 넣기 · 예측 · 보간은 `SeatPawnReplicationServer` 와 `SeatPawnReplicationClient` 가 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Framework/Runtime/Character/Control/SeatPawnReplicationClient.h"
#include "Game/Framework/Runtime/Character/Control/SeatPawnReplicationServer.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeek/HideSeekNetState.h"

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

    private:
        PROPERTY( Category = "Network", DisplayName = "Seat Count", Min = 2, Max = 16 )
        int32 _seatCount{ 4 };

        PROPERTY( Transient )
        vector<uint64> _listRoster{}; ///< 자리 번호 → 참가자 오브젝트 번호
        PROPERTY( Transient )
        vector<int32> _listConnectionKey{}; ///< 서버: 자리마다 조종자를 세운 연결 + 1(0 은 없음)
        // 클라이언트: 받은 붓칠 레코드입니다. 몸(복제)이 레코드보다 늦게 생길 수 있어 들고 있다가 겁니다.
        PROPERTY( Transient )
        vector<SeatRecord> _listPaintRecord{};
        PROPERTY( Transient )
        SeatPawnReplicationServer _replicationServer{};
        PROPERTY( Transient )
        SeatPawnReplicationClient _replicationClient{};
    };
} // namespace sw
