/**
 * @file ShaderBatchCookerTestAccess.h
 * @brief 테스트가 `ShaderBatchCooker` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"

#include "Engine/System/Config/RHIBackend.h"

#if defined( SW_SHIPPING )
    #error "ShaderBatchCookerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShaderBatchCookerTestAccess @brief `ShaderBatchCooker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderBatchCookerTestAccess
    {
        static vector<ShaderCookRequest> selectSample( const vector<ShaderCookRequest>& listRequest, const vector<ShaderCookSampleAxis>& listAxis ) { return ShaderBatchCooker::selectSample( listRequest, listAxis ); }
        static ShaderCookSummary         cookRequests( const AbsolutePath& cookedDir, const vector<ShaderCookRequest>& listRequest, const vector<RHIBackend>& listTargetFormat ) { return ShaderBatchCooker::cookRequests( cookedDir, listRequest, listTargetFormat ); }
    };
} // namespace sw
