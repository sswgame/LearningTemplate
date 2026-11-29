#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "DevTools/Client/Cook/ShaderCookDriver.h"
#include "DevTools/Cook/IShaderCookService.h"
#include "DevTools/Cook/SceneCooker.h"
#include "DevTools/Cook/ShippedRenderLayer.h"

#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    namespace
    {
        /** @brief 셰이더 쿠킹 창구(`IShaderCookService`)의 렌더러 구현입니다. 상태가 없다 — 쿠커(`ShaderCookDriver`)에 넘기기만 한다. */
        class ShaderCookService final : public IShaderCookService
        {
        public:
            bool cookAllShaders( const AbsolutePath& cookedDir, ShaderTargetFormat format, ShaderCookScope scope, const unordered_set<string>* pReachedAsset ) override
            {
                const ShaderCookSummary summary = ShaderCookDriver::cookAllShaders( cookedDir, {}, format, scope, pReachedAsset );
                return summary.isClean();
            }

            bool verifyCookedShaders( const AbsolutePath& cookedDir, ShaderTargetFormat format, const unordered_set<string>* pReachedAsset ) override
            {
                vector<string> listProblem;
                ShaderCookDriver::verifyCookedShaders( cookedDir, format, pReachedAsset, listProblem );
                for ( const string& problem : listProblem )
                {
                    SW_LOG_ERROR_ID( "Headless.ShaderCookProblem", "[%#] %#", ShaderCooker::getSubfolderForFormat( format ), problem );
                }
                return listProblem.empty();
            }

            bool collectRequestedBinaries( ShaderTargetFormat format, unordered_map<string, vector<vector<string>>>& outMapBinaryOrigin ) override
            {
                return ShaderCookDriver::collectRequestedBinaries( format, outMapBinaryOrigin );
            }

            bool writeCompilePlan( const AbsolutePath& planFile ) override { return ShaderCookDriver::writeCompilePlan( planFile ); }

            bool findMissingRenderFeatures( const vector<ShippedRenderLayer>& listLayer, span<const RenderPipelineFeature> listRequired, vector<SceneRenderFeatureGap>& outListGap ) override
            {
                static constexpr RenderPipelineFeature                 kArrSceneFeature[] = { RenderPipelineFeature::VolumetricClouds, RenderPipelineFeature::VolumetricFog,
                                                                                              RenderPipelineFeature::DBufferDecal, RenderPipelineFeature::DepthOfField,
                                                                                              RenderPipelineFeature::MotionBlur, RenderPipelineFeature::ContactShadow,
                                                                                              RenderPipelineFeature::ScreenSpaceReflection }; // `SceneCooker::collectRenderFeatures` 가 내는 기능
                unordered_map<string, unique_ptr<RenderPipelineAsset>> mapPipeline;                                                           // 층마다 같은 파일이 되풀이되어 한 번만 읽는다
                for ( const ShippedRenderLayer& layer : listLayer )
                {
                    const RenderPipelineAsset* pChosen = nullptr;
                    string                     chosenPath;
                    for ( const DataPath& path : layer._render._listRenderPipeline )
                    {
                        auto pipelineIt = mapPipeline.find( path.get() );
                        if ( pipelineIt == mapPipeline.end() )
                        {
                            unique_ptr<RenderPipelineAsset> pPipeline = make_unique<RenderPipelineAsset>();
                            if ( pPipeline->loadFromXMLFile( AssetID{ string_view( path.get() ) } ) == false )
                            {
                                SW_LOG_ERROR_ID( "SceneCooker.ShippedPipelineUnreadable", "Scene cook: shipped pipeline '%#' (render layer '%#') could not be read", path.get(), layer._sourceName );
                                return false;
                            }
                            pipelineIt = mapPipeline.emplace( path.get(), std::move( pPipeline ) ).first;
                        }
                        bool bSupportsAll = true;
                        for ( const RenderPipelineFeature feature : listRequired )
                            bSupportsAll = bSupportsAll && pipelineIt->second->supportsFeature( feature );
                        if ( bSupportsAll )
                        {
                            pChosen    = pipelineIt->second.get();
                            chosenPath = path.get();
                            break;
                        }
                    }
                    if ( pChosen == nullptr )
                    {
                        SW_LOG_ERROR_ID( "SceneCooker.ShippedPipelineMissesPackFeatures", "Scene cook: no pipeline in the family of render layer '%#' provides every feature the pack requires (_listRequiredRenderFeature)", layer._sourceName );
                        return false;
                    }
                    for ( const RenderPipelineFeature feature : kArrSceneFeature )
                    {
                        // 층에 켜고 끄는 칸이 있는 기능은 층이 꺼야 하고(설정 메뉴가 그리지 않는 효과를 켜게 두지 않는다), 칸이 없는 화면 효과는 파일이 뺐다고 적으면 된다(언리얼 모바일이 SSR · 접촉 그림자를 조용히 빼는 자리).
                        const bool bOmitted = layer._render.findFeatureEnabledFlag( feature ) == nullptr && pChosen->isDeclaredUnsupported( feature );
                        if ( layer._render.isFeatureScaledOff( feature ) || pChosen->supportsFeature( feature ) || bOmitted )
                            continue;
                        outListGap.push_back( SceneRenderFeatureGap{ feature, layer._sourceName, chosenPath } );
                    }
                }
                return true;
            }
        };

        ShaderCookService                   s_shaderCookService;
        const IShaderCookService::Registrar s_shaderCookServiceRegistrar{ s_shaderCookService };
    } // namespace
} // namespace sw
