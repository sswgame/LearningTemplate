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
    namespace
    {
        /** @brief 좁은 색 버퍼를 골랐고 읽은 파이프라인에 그 판이 있으면 그 판으로 바꿉니다. */
        RenderPipelineRequest chooseColorFormats( RenderPipelineRequest request, bool bCompactColor )
        {
            const bool bHasVariant = request._asset != nullptr && request._asset->getCompactColorVariant() != nullptr;
            if ( bCompactColor && bHasVariant )
            {
                shared_ptr<const RenderPipelineAsset> pVariant = request._asset->getCompactColorVariant();
                request._asset                                 = std::move( pVariant );
            }
            return request;
        }
    } // namespace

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
            return chooseColorFormats( load( choice._commandLinePath ), choice._bCompactColor );

        const bool          bDeferred = choice._bDeferred && choice._deferredPath.empty() == false;
        vector<string_view> listPath  = bDeferred ? vector<string_view>{ choice._deferredPath } : vector<string_view>{};
        if ( bDeferred == false )
        {
            // 기본 파일을 먼저 본다. 계열 안에 있는지는 엔진 설정 읽기가 이미 봤다(`RenderSettings::validate`).
            if ( choice._defaultPath.empty() == false )
                listPath.push_back( choice._defaultPath );
            for ( const string_view path : choice._listFamilyPath )
            {
                if ( path != choice._defaultPath )
                    listPath.push_back( path );
            }
        }
        for ( const string_view path : listPath )
        {
            RenderPipelineRequest request = load( path );
            if ( request._asset == nullptr )
                return request; // 계열 파일을 읽지 못한 것은 그 오류다 — 다음 변형으로 넘어가면 기본 파일의 고장을 가린다
            bool bSupportsAll = true;
            for ( const RenderPipelineFeature feature : choice._listRequiredFeature )
            {
                bSupportsAll = bSupportsAll && request._asset->supportsFeature( feature );
            }
            if ( bSupportsAll )
                return chooseColorFormats( std::move( request ), choice._bCompactColor );
        }

        StringBuilder<constant::buffer::kMax512> familyBuilder;
        for ( const string_view path : listPath )
        {
            familyBuilder.appendFormat( familyBuilder.view().empty() ? "%#" : ", %#", path );
        }
        StringBuilder<constant::buffer::kMax256> featureBuilder;
        for ( const RenderPipelineFeature feature : choice._listRequiredFeature )
        {
            featureBuilder.appendFormat( featureBuilder.view().empty() ? "%#" : ", %#", EnumNameCache::getEnumName( feature ) );
        }
        SW_LOG_ERROR_ID( "FrameRenderer.NoPipelineSupportsFeatures", "No render pipeline in the family [%#] provides the features the game requires [%#] - add a variant to _listRenderPipeline or drop the requirement",
                         familyBuilder.view(), featureBuilder.view() );
        RenderPipelineRequest failed{};
        failed._path = listPath.empty() ? string{} : string( listPath.front() );
        return failed;
    }
} // namespace sw
