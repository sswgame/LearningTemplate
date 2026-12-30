#include "pch.h"

#include "Dev/Tools/Client/Cook/RenderPipelineCoverage.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    optional<RenderPipelineFeature> RenderPipelineCoverage::findUndeclaredFeature( const RenderPipelineAsset& pipeline )
    {
        const RenderPipelineDesc& desc = pipeline.getDesc();
        if ( desc._shadingModel == RenderPipelineShadingModel::Custom )
            return nullopt;
        for ( const RenderPipelineFeature feature : EnumRange<RenderPipelineFeature>{} )
        {
            if ( pipeline.supportsFeature( feature ) == false && VectorUtil::contains( desc._listUnsupportedFeature, feature ) == false )
                return feature;
        }
        return nullopt;
    }

    const utf8* RenderPipelineCoverage::findMissingMaterialPass( const RenderPipelineAsset& pipeline, const vector<string>& listMaterialDefine )
    {
        const vector<RenderGraphPassDesc>& listPass    = pipeline.getDesc()._listPass;
        const bool                         bSceneColor = ContainerUtil::containsIf( listPass, [&]( const RenderGraphPassDesc& pass )
        {
            const RenderPassTypeInfo& info = RenderPassTypeInfo::find( pass._type );
            return info.shouldDrawSceneMeshes() && info.shouldApplyViewMode() && info.shouldDrawBatchListOf( &listMaterialDefine ) &&
                   pass._resolvedMaterialFilter.shouldDraw( &listMaterialDefine );
        } );
        if ( bSceneColor == false )
            return kMissingSceneColorPass;
        for ( const RenderPassTypeInfo& info : RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType )
        {
            // 줄의 글은 표가 사는 동안(엔진이 내릴 때까지) 산다 — 돌려주는 포인터가 그 글을 가리킨다.
            const string& featureDefine = info.getDefaultMaterialFilter()._requiredDefine;
            // 장면 색 패스가 요구하는 define(포워드 전용)은 그릴 패스를 고르는 표지라 위 판정이 본다.
            const bool bSceneColorPass = featureDefine.empty() == false && info.shouldDrawSceneMeshes() && info.shouldApplyViewMode() == false;
            if ( bSceneColorPass == false || MaterialPermutation::hasDefineName( listMaterialDefine, featureDefine ) == false )
                continue;
            const bool bFeaturePass = ContainerUtil::containsIf( listPass, [&]( const RenderGraphPassDesc& pass )
            { return pass._resolvedMaterialFilter._requiredDefine == featureDefine && pass._resolvedMaterialFilter.shouldDraw( &listMaterialDefine ); } );
            if ( bFeaturePass == false )
                return featureDefine.c_str();
        }
        return nullptr;
    }
} // namespace sw
