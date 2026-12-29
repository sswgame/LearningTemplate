#include "pch.h"

#include "Dev/Tools/Cook/CookStage.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( CookStage::getEntries, const CookStage, "CookStage", RegistrationOrder::ByOrderThenName )

    bool CookStage::runAll( const CookStageContext& context )
    {
        bool bSucceeded = true;
        for ( const CookStage* pStage : getEntries().getItems() )
        {
            const Stopwatch       stopwatch;
            const CookStageResult result = pStage->_pRun( context );
            SW_LOG_INFO_ID( "CookStage.Finished", "쿠킹 단계 '%#': 출력 %# 개, 실패 %# 개, %# ms", pStage->_pName, result._writtenCount, result._failedCount, stopwatch.getElapsed().toMilliseconds() );
            const bool bOutputMissing = pStage->_bOutputRequired != SW_FALSE && result._writtenCount == 0;
            if ( bOutputMissing )
                SW_LOG_ERROR_ID( "CookStage.OutputMissing", "쿠킹 단계 '%#' 이 쓴 출력이 없다 - 콘텐츠 루트 '%#' 를 본다", pStage->_pName, context._contentRoot.str() );
            bSucceeded = bSucceeded && result._failedCount == 0 && bOutputMissing == false;
        }
        return bSucceeded;
    }
} // namespace sw
