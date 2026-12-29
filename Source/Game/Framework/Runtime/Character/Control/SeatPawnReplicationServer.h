/**
 * @file SeatPawnReplicationServer.h
 * @brief 자리(`SeatSession`) 넷 게임에서 서버가 받은 폰 입력을 원격 조종자에 넣습니다. 클라이언트 쪽은 `SeatPawnReplicationClient` 입니다.
 * @details 언리얼 `CharacterMovementComponent` 의 `ServerMove` 가 맡는 일이다. 어느 몸이 어느 자리인지와 무엇을 상태에 싣는지는 게임의 `SeatNetSessionComponent` 파생이 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

namespace sw
{
    class PawnComponent;
    class RemoteControllerComponent;

    /** @brief 서버: 자리마다 받은 버튼 행동과 원격 조종자에 넣은 입력 차례입니다. */
    class SW_GAME_API SeatPawnReplicationServer
    {
    public:
        SeatPawnReplicationServer() = default;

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
} // namespace sw
