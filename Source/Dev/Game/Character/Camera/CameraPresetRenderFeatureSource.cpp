#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Scene/SceneCookTransform.h"

#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Config/PackEngineSettings.h"

#include "Game/Framework/Runtime/Character/Camera/CameraModeState.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

namespace sw
{
    namespace
    {
        struct CameraPresetRenderFeatureSourceInternal
        {
            /**
             * @brief 카메라 프리셋 카탈로그 @p assetID 의 렌즈가 실행 중에 켜는 렌더 기능(피사계 심도)을 @p outList 에 더합니다.
             * @details 실행 때와 같은 길로 프리셋을 포즈로 풀어(`CameraModeState::evaluatePreset`) 카메라에 얹힐 렌즈(`CameraPose::applyLensToCamera`)를 본다.
             *          판정은 씬 쿠킹의 카메라 컴포넌트와 같다(조리개를 연 원근 렌즈).
             */
            static bool collect( string_view assetID, vector<RenderPipelineFeature>& outList )
            {
                // 실행 때와 같은 입구(공유 캐시)로 읽는다 — 종류의 로더가 거는 스키마 검사도 같다.
                const SharedAssetRef<CameraPresetCatalog> pCatalog = SharedAssetCache<CameraPresetCatalog>::acquire( assetID );
                if ( pCatalog == nullptr )
                    return false;
                for ( size_t index = 0; index < pCatalog->getCount(); ++index )
                {
                    const CameraPose pose              = CameraModeState::evaluatePreset( pCatalog->getAt( index ), CameraTarget{} );
                    const bool       bUsesDepthOfField = pose._bOrthographic == SW_FALSE && pose._depthOfField.hasDepthOfField();
                    if ( bUsesDepthOfField && VectorUtil::contains( outList, RenderPipelineFeature::DepthOfField ) == false )
                        outList.push_back( RenderPipelineFeature::DepthOfField );
                }
                return true;
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( renderFeatureSource, RenderFeatureSource, RenderFeatureSourceRegistrar, CameraPresetLens, "CameraPresetLens", CameraPresetCatalog::kAssetType._pathRule._suffix.data(),
                            &CameraPresetRenderFeatureSourceInternal::collect );
} // namespace sw
