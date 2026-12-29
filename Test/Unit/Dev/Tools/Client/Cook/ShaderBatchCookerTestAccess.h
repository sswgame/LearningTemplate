/**
 * @file ShaderBatchCookerTestAccess.h
 * @brief 테스트가 `ShaderBatchCooker` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"

#include "Engine/System/Config/RHIBackend.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ShaderBatchCookerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShaderBatchCookerTestAccess @brief `ShaderBatchCooker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderBatchCookerTestAccess
    {
        static constexpr const utf8* kSelectSample = "selectSample";
        static constexpr const utf8* kCookRequests = "cookRequests";

        static vector<ShaderCookRequest> selectSample( const vector<ShaderCookRequest>& listRequest, const vector<ShaderCookSampleAxis>& listAxis ) { return test::ReflectedMethod<vector<ShaderCookRequest>( const vector<ShaderCookRequest>&, const vector<ShaderCookSampleAxis>& )>::callStatic<ShaderBatchCooker>( kSelectSample, listRequest, listAxis ); }
        static ShaderCookSummary         cookRequests( const AbsolutePath& cookedDir, const vector<ShaderCookRequest>& listRequest, const vector<RHIBackend>& listTargetFormat ) { return test::ReflectedMethod<ShaderCookSummary( const AbsolutePath&, const vector<ShaderCookRequest>&, const vector<RHIBackend>& )>::callStatic<ShaderBatchCooker>( kCookRequests, cookedDir, listRequest, listTargetFormat ); }
    };
} // namespace sw
