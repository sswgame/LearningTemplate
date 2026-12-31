#include "pch.h"

#include "Dev/Tools/Client/Render/PendingTextureRead.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    RHISubmitResult PendingTextureRead::submit( IRHIDevice& device, RHITextureHandle texture, uint32 mip )
    {
        discard();
        const RHITransferSubmit submitted = device.submitTextureReadback( texture, mip, 0, _layout );
        if ( submitted.isAccepted() )
        {
            _pDevice = &device;
            _ticket  = submitted._ticket;
        }
        return submitted._result;
    }

    AsyncLoadState PendingTextureRead::poll( vector<uint8>& outBytes )
    {
        const AsyncLoadState state = isSubmitted() ? _pDevice->pollTransfer( _ticket ) : AsyncLoadState::Failed;
        if ( state == AsyncLoadState::Pending )
            return state;
        const bool bTaken = state == AsyncLoadState::Ready && _pDevice->takeTextureReadback( _ticket, outBytes );
        if ( bTaken )
            _ticket = RHITransferTicket{}; // 가져간 결과는 버리지 않는다
        discard();
        return bTaken ? AsyncLoadState::Ready : AsyncLoadState::Failed;
    }

    void PendingTextureRead::discard()
    {
        if ( isSubmitted() )
            _pDevice->discardTextureReadback( _ticket );
        _ticket  = RHITransferTicket{};
        _pDevice = nullptr;
    }
} // namespace sw
