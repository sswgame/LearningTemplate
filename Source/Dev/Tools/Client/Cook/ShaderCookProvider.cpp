#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"
#include "Dev/Tools/Cook/IShaderCookProvider.h"
#include "Dev/Tools/Cook/SceneCooker.h"
#include "Dev/Tools/Cook/ShippedRenderLayer.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    namespace
    {
        /** @brief 셰이더 쿠킹 창구(`IShaderCookProvider`)의 렌더러 구현입니다. 상태가 없다 — 쿠커(`ShaderBatchCooker`)에 넘기기만 한다. */
        class ShaderCookProvider final : public IShaderCookProvider
        {
        public:
            bool cookAllShaders( const AbsolutePath& cookedDir, const vector<RHIBackend>& listFormat, ShaderCookScope scope ) override
            {
                const ShaderCookSummary summary = ShaderBatchCooker::cookAllShaders( cookedDir, {}, listFormat, scope );
                return summary.isClean();
            }

            bool bakeDevelopmentShaders() override { return ShaderBatchCooker::bakeDevelopmentShaders(); }

            bool validateCookedShaders( const AbsolutePath& cookedDir, const vector<RHIBackend>& listFormat ) override
            {
                vector<string> listProblem;
                ShaderBatchCooker::validateCookedShaders( cookedDir, listFormat, listProblem );
                return logProblems( listProblem );
            }

            bool cookShadersForPack( const AbsolutePath& cookedDir, RHIBackend format, const unordered_set<string>& uniqueReachedAsset,
                                     PackShaderBinaryMap& outMapRequestedBinary ) override
            {
                vector<string> listProblem;
                const bool     bClean = ShaderBatchCooker::cookShadersForPack( cookedDir, format, uniqueReachedAsset, outMapRequestedBinary, listProblem );
                return logProblems( listProblem ) && bClean;
            }

            /** @brief 판정 문제를 오류 로그로 남깁니다. 없으면 true 입니다. */
            static bool logProblems( const vector<string>& listProblem )
            {
                for ( const string& problem : listProblem )
                {
                    SW_LOG_ERROR_ID( "Headless.ShaderCookProblem", "%#", problem ); // 폴더 문제는 형식 폴더(`.../shaders/bin/<rhi>`)를 앞에 단다
                }
                return listProblem.empty();
            }

            bool writeCompilePlan( const AbsolutePath& planFile ) override { return ShaderBatchCooker::writeCompilePlan( planFile ); }

            bool tryGetMissingRenderFeatures( const vector<ShippedRenderLayer>& listLayer, span<const RenderPipelineFeature> listRequired, vector<SceneRenderFeatureGap>& outListGap ) override
            {
                /** @brief 씬 기능 하나와, 그것이 화면 효과라 파일의 `_listUnsupportedFeature` 선언만으로 자리에서 빠지는지입니다. */
                struct SceneFeatureRow
                {
                    RenderPipelineFeature _feature;
                    bool                  _bScreenEffect;
                };
                // `SceneCooker::collectRenderFeatures` 가 내는 기능. 빠질 수 있는 것은 층에 칸이 없는 화면 효과(접촉 그림자 · SSR)뿐이다(언리얼 모바일이 조용히 빼는 자리).
                // DBuffer 데칼은 층 칸이 없어도 빠지지 않는다 — 포워드가 기본인 층은 팩이 요구해야 프리패스 판을 고르고, 프리패스 없는 포워드가 데칼을 뺐다고 적어도 씬의 데칼은 그려지지 않는다.
                static constexpr SceneFeatureRow kArrSceneFeature[] = {
                    {     RenderPipelineFeature::VolumetricClouds, false},
                    {        RenderPipelineFeature::VolumetricFog, false},
                    {         RenderPipelineFeature::DBufferDecal, false},
                    {         RenderPipelineFeature::DepthOfField, false},
                    {           RenderPipelineFeature::MotionBlur, false},
                    {        RenderPipelineFeature::ContactShadow,  true},
                    {RenderPipelineFeature::ScreenSpaceReflection,  true},
                };
                unordered_map<string, unique_ptr<RenderPipelineAsset>> mapPipeline; // 층마다 같은 파일이 되풀이되어 한 번만 읽는다
                for ( const ShippedRenderLayer& layer : listLayer )
                {
                    const RenderPipelineAsset* pChosen = nullptr;
                    string                     chosenPath;
                    for ( const string_view familyPath : layer._render.makePipelineOrder() )
                    {
                        const string path{ familyPath };
                        auto         pipelineIt = mapPipeline.find( path );
                        if ( pipelineIt == mapPipeline.end() )
                        {
                            unique_ptr<RenderPipelineAsset> pPipeline = make_unique<RenderPipelineAsset>();
                            if ( pPipeline->load( AssetID{ familyPath }, SerializeFormat::XML ) == false )
                            {
                                SW_LOG_ERROR_ID( "SceneCooker.ShippedPipelineUnreadable", "Scene cook: shipped pipeline '%#' (render layer '%#') could not be read", path, layer._sourceName );
                                return false;
                            }
                            pipelineIt = mapPipeline.emplace( path, std::move( pPipeline ) ).first;
                        }
                        bool bSupportsAll = true;
                        for ( const RenderPipelineFeature feature : listRequired )
                        {
                            bSupportsAll = bSupportsAll && pipelineIt->second->supportsFeature( feature );
                        }
                        if ( bSupportsAll )
                        {
                            pChosen    = pipelineIt->second.get();
                            chosenPath = path;
                            break;
                        }
                    }
                    if ( pChosen == nullptr )
                    {
                        SW_LOG_ERROR_ID( "SceneCooker.ShippedPipelineMissesPackFeatures", "Scene cook: no pipeline in the family of render layer '%#' provides every feature the pack requires (_listRequiredRenderFeature)", layer._sourceName );
                        return false;
                    }
                    for ( const SceneFeatureRow& row : kArrSceneFeature )
                    {
                        // 층에 켜고 끄는 칸이 있는 기능은 층이 꺼야 한다(설정 메뉴가 그리지 않는 효과를 켜게 두지 않는다).
                        const RenderPipelineFeature feature  = row._feature;
                        const bool                  bOmitted = row._bScreenEffect && layer._render.findFeatureEnabledFlag( feature ) == nullptr && VectorUtil::contains( pChosen->getDesc()._listUnsupportedFeature, feature );
                        const bool                  bCovered = layer._render.isFeatureScaledOff( feature ) || pChosen->supportsFeature( feature ) || bOmitted;
                        if ( bCovered )
                            continue;
                        outListGap.push_back( SceneRenderFeatureGap{ feature, layer._sourceName, chosenPath } );
                    }
                }
                return true;
            }
        };

        ShaderCookProvider                      s_shaderCookProvider;
        const IShaderCookProvider::AutoRegister s_shaderCookProviderAutoRegister{ &s_shaderCookProvider };
    } // namespace
} // namespace sw
