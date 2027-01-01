#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHITextureTransferUtil.h"

namespace sw
{
    void RHITextureTransferUtil::reportReadbackNotCompleted( RHITransferTicket ticket, const utf8* pBackendName )
    {
        SW_LOG_ERROR_ID( "RHI.TakeTextureReadbackNotCompleted", "%#: takeTextureReadback: ticket %# has not completed", pBackendName, ticket._serial );
    }

    void RHITextureTransferUtil::reportNotPendingReadback( RHITransferTicket ticket, const utf8* pBackendName )
    {
        SW_LOG_ERROR_ID( "RHI.TakeTextureReadbackNotPending", "%#: takeTextureReadback: ticket %# is not a pending texture readback (an upload ticket, a failed readback, or already taken or discarded)",
                         pBackendName, ticket._serial );
    }
} // namespace sw
