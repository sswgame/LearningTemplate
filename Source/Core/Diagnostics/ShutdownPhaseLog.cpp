#include "pch.h"

#include "Core/Diagnostics/ShutdownPhaseLog.h"

#include "Core/Log/Logger.h"

namespace sw
{
    void ShutdownPhaseLog::write( [[maybe_unused]] const utf8* pOwnerName, [[maybe_unused]] const utf8* pPhaseName )
    {
        SW_LOG_INFO_ID( "Shutdown.PhaseEnded", "%# 종료 단계 끝: %#", pOwnerName, pPhaseName );
    }
} // namespace sw
