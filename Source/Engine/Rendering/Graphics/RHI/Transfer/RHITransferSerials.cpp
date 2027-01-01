#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"

#include "Core/Diagnostics/CallStackCapture.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHIStagingAllocator.h"

namespace sw
{
    RHITransferSerials::RHITransferSerials( uint32 deviceGeneration )
        : _lastIssued{ 0 }
        , _watermark{ 0 }
        , _generation{ deviceGeneration }
        , _bLost{ SW_FALSE }
    {
        SW_ASSERT( deviceGeneration != 0 && "0 is 'no generation' - the registry numbers devices from 1" );
    }

    uint64 RHITransferSerials::issue()
    {
        return _lastIssued.fetch_add( 1, std::memory_order_acq_rel ) + 1;
    }

    void RHITransferSerials::advanceWatermark( uint64 serial )
    {
        // 잃은 장치의 "끝남" 은 GPU 가 거기를 지났다는 뜻이 아니다(실패한 대기 뒤의 `retireAll`, 손실과 함께 풀리는 WebGPU 큐 완료). 백엔드마다 보지 않고 여기서 막는다.
        if ( isLost() )
            return;
        _watermark.fetch_max( serial, std::memory_order_acq_rel );
    }

    bool RHITransferSerials::markLost()
    {
        return _bLost.exchange( SW_TRUE, std::memory_order_acq_rel ) == SW_FALSE;
    }

    RHISubmitResult RHITransferSerials::classifyStagingAllocation( RHIStagingAllocateResult result ) const
    {
        if ( isLost() )
            return RHISubmitResult::Rejected;
        switch ( result )
        {
            case RHIStagingAllocateResult::Allocated:
            {
                return RHISubmitResult::Accepted;
            }
            case RHIStagingAllocateResult::Full:
            {
                return RHISubmitResult::Busy;
            }
            case RHIStagingAllocateResult::TooLarge:
            {
                return RHISubmitResult::Rejected;
            }
        }
        return RHISubmitResult::Rejected;
    }

    AsyncLoadState RHITransferSerials::classify( RHITransferTicket ticket ) const
    {
        if ( ticket.isValid() == false )
        {
            SW_LOG_ERROR_ID( "RHI.TransferTicketInvalid", "pollTransfer: the ticket is invalid (serial 0): the submit was not accepted" );
            return AsyncLoadState::Failed;
        }
        if ( ticket._deviceGeneration != _generation )
        {
            SW_LOG_ERROR_ID( "RHI.TransferTicketInvalid", "pollTransfer: the ticket %# is from device generation %# but this device is generation %# (the backend was replaced)", ticket._serial,
                             ticket._deviceGeneration, _generation );
            return AsyncLoadState::Failed;
        }
        if ( ticket._serial > getLastIssued() )
        {
            SW_LOG_ERROR_ID( "RHI.TransferTicketInvalid", "pollTransfer: the ticket %# was never issued (last issued %#)", ticket._serial, getLastIssued() );
            return AsyncLoadState::Failed;
        }
        if ( isComplete( ticket._serial ) )
            return AsyncLoadState::Ready;
        if ( isLost() )
            return AsyncLoadState::Failed;
        return AsyncLoadState::Pending;
    }

    bool RHITransferSerials::isFirstUploadComplete( const RHITextureTransferSerials& marks ) const
    {
        const uint64 firstUploadSerial = marks._firstSerial.load(); // 첫 업로드만 본다(RHITextureTransferSerials)
        return firstUploadSerial == 0 || isComplete( firstUploadSerial );
    }
} // namespace sw
