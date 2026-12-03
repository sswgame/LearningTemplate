#include "pch.h"

#include "Engine/Graphics/RHI/Transfer/RHITextureTransferDriver.h"

namespace sw
{
    void RHITextureTransferDriver::reportReadbackNotCompleted( RHITransferTicket ticket, const utf8* pBackendName )
    {
        SW_LOG_ERROR_ID( "RHI.TakeTextureReadbackNotCompleted", "%#: takeTextureReadback: ticket %# has not completed", pBackendName, ticket._serial );
    }

    void RHITextureTransferDriver::reportNotPendingReadback( RHITransferTicket ticket, const utf8* pBackendName )
    {
        SW_LOG_ERROR_ID( "RHI.TakeTextureReadbackNotPending", "%#: takeTextureReadback: ticket %# is not a pending texture readback (an upload ticket, or already taken or discarded)",
                         pBackendName, ticket._serial );
    }
} // namespace sw
