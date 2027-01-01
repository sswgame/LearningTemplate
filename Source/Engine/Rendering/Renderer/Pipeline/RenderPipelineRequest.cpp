#include "pch.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineRequest.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    RenderPipelineRequest RenderPipelineRequest::load( string_view path )
    {
        // 공유 캐시가 경로마다 한 벌을 나눈다 — 받은 판을 그대로 쥔다(다시 읽힌 판은 `FrameRendererSubsystem` 이 다시 골라 넘긴다). 읽지 못하면 빈 판이고 이유는 로그에 있다.
        RenderPipelineRequest request{};
        request._path  = string( path );
        request._asset = SharedAssetCache<RenderPipelineAsset>::load( path ).snapshot();
        return request;
    }

    RenderPipelineRequest RenderPipelineRequest::choose( const Choice& choice )
    {
        if ( choice._commandLinePath.empty() == false )
            return load( choice._commandLinePath );

        for ( const string_view path : choice._listFamilyPath )
        {
            RenderPipelineRequest request = load( path );
            if ( request._asset == nullptr )
                return request; // 계열 파일을 읽지 못한 것은 그 오류다 — 다음 변형으로 넘어가면 기본 파일의 고장을 가린다
            bool bSupportsAll = choice._bForward == false || request._asset->getDesc()._shadingModel == RenderPipelineShadingModel::Forward;
            for ( const RenderPipelineFeature feature : choice._listRequiredFeature )
            {
                bSupportsAll = bSupportsAll && request._asset->supportsFeature( feature );
            }
            if ( bSupportsAll )
                return request;
        }

        StringBuilder<constant::buffer::kMax512> familyBuilder;
        for ( const string_view path : choice._listFamilyPath )
        {
            familyBuilder.appendFormat( familyBuilder.view().empty() ? "%#" : ", %#", path );
        }
        StringBuilder<constant::buffer::kMax256> featureBuilder;
        for ( const RenderPipelineFeature feature : choice._listRequiredFeature )
        {
            featureBuilder.appendFormat( featureBuilder.view().empty() ? "%#" : ", %#", EnumNameCache::getEnumName( feature ) );
        }
        SW_LOG_ERROR_ID( "FrameRenderer.NoPipelineSupportsFeatures", "No render pipeline in the family [%#] provides the features the game requires [%#]%# - add a variant to _listRenderPipeline or drop the requirement",
                         familyBuilder.view(), featureBuilder.view(), choice._bForward ? " with forward shading (-gv_forwardShading)" : "" );
        RenderPipelineRequest failed{};
        failed._path = choice._listFamilyPath.empty() ? string{} : string( choice._listFamilyPath.front() );
        return failed;
    }
} // namespace sw
