#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/SeatPawnReplicationServer.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    void SeatPawnReplicationServer::beginUpdate( const vector<SeatAction>& listAction, int32 seatCount )
    {
        _listPendingButton.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        _listQueuedInput.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        _listAppliedInput.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        ++_intentTick;
        const int32 limit = MathUtil::min( seatCount, SeatSessionMessage::kMaxSeatCount );
        for ( const SeatAction& action : listAction )
        {
            const bool bKnownSeat = SeatNetSessionComponent::kHostSeat < action._seat && action._seat < limit;
            if ( bKnownSeat && action._action < static_cast<uint32>( ControlIntent::kButtonCount ) )
                _listPendingButton[static_cast<size_t>( action._seat )] |= 1u << action._action;
        }
    }

    void SeatPawnReplicationServer::driveSeat( int32 seat, RemoteControllerComponent* pController, const PawnComponent* pPawn, const SeatInput* pInput, uint32 blockedMask )
    {
        const size_t slot = static_cast<size_t>( seat );
        if ( slot >= _listPendingButton.size() )
            return;
        // 지난 갱신에 넣은 입력이 이번 프레임의 틱에서 폰에 들었다 — 지금 몸 자리는 그 입력까지다
        _listAppliedInput[slot]  = _listQueuedInput[slot];
        _listQueuedInput[slot]   = 0;
        const uint32 pending     = _listPendingButton[slot];
        _listPendingButton[slot] = 0; // 조종할 수 없는 자리의 행동은 버린다
        const bool bBodyReady    = pController != nullptr && pPawn != nullptr;
        if ( bBodyReady == false || pInput == nullptr )
            return;

        ControlIntent intent{};
        intent._move         = pInput->_move;
        intent._controlYaw   = pInput->_yaw;
        intent._controlPitch = pInput->_pitch;
        const int32 count    = pPawn->getButtonCount();
        for ( int32 button = 0; button < count; ++button )
        {
            const uint32 bit = 1u << button;
            if ( ( blockedMask & bit ) != 0 )
                continue;
            if ( ( pInput->_buttonMask & bit ) != 0 )
                intent.setButton( button, true );
            if ( ( pending & bit ) != 0 )
                (void)intent.addTrigger( button, pInput->_yaw, pInput->_pitch, ControlViewTick::makePresent() ); // 한 프레임에 6 개를 넘는 행동은 버린다
        }
        pController->receiveIntent( _intentTick, intent );
        _listQueuedInput[slot] = pInput->_sequence;
    }

    uint32 SeatPawnReplicationServer::getAppliedInput( int32 seat ) const
    {
        const size_t slot = static_cast<size_t>( seat );
        return slot < _listAppliedInput.size() ? _listAppliedInput[slot] : 0u;
    }
} // namespace sw
