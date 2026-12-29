#include "pch.h"

#include "Editor/Base/Commands/Scene/ReflectionProbeCapture.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Renderer/Capture/SceneCapture.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewCollector.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    namespace
    {
        struct ReflectionProbeCaptureInternal
        {
            /** @brief @p camera 로 몇 장 그린 뒤 `LitColor` 를 읽어 @p outFace 의 바이트 · 행 간격에 담습니다(풀지 않는다). */
            static expected<void> captureFace( SceneCapture& sceneCapture, Scene& scene, CameraComponent& camera, uint32 size, ReflectionProbeFaceCapture& outFace )
            {
                outFace._bytes.clear();
                // 씬 → 패킷은 이 스레드가, 그리기 · 읽기는 렌더 스레드가 한다(`SceneCapture`). 읽는 것은 후처리 앞의 조명 결과(`LitColor`)다.
                SceneCaptureRequest request{};
                request._view._settings       = RenderViewCollector::makeMainSettings( &camera, RenderViewCollector::kCaptureAutoScale );
                request._view._viewProj       = camera.getViewProjectionMatrix( 1.0f );
                request._view._cameraPosition = camera.getCameraPosition();
                request._view._width          = size;
                request._view._height         = size;
                request._attachmentName       = GBufferLayout::kLitColorName; // 하늘 · 반투명 뒤, 블룸 · 톤맵 앞, RGBA16F
                SceneCaptureResult result;
                if ( sceneCapture.capture( scene, request, result ) == false )
                    return unexpected( Error{ ErrorType::InvalidArgument, "the capture renderer could not draw or read LitColor" } );
                const bool bExpectedLayout = result._format == RHIFormat::R16G16B16A16_FLOAT && result._layout._width == size && result._layout._height == size;
                if ( bExpectedLayout == false )
                    return unexpected( Error{ ErrorType::InvalidArgument, "LitColor is not an RGBA16F target of the capture size - the deferred pipeline changed" } );
                // 풀기(half → float)는 여기서 하지 않는다 - GPU 가 없어도 되는 CPU 일이라 워커가 접기 · 거르기와 함께 한다(`ReflectionProbeFaceSet::makeProbeData`).
                outFace._bytes    = std::move( result._bytes );
                outFace._rowBytes = result._layout._rowBytes;
                outFace._size     = size;
                return {};
            }

            /** @brief 프로브 하나를 면 여섯으로 찍어 @p outFaceSet 에 담습니다. 실패하면 그 까닭입니다. */
            static expected<void> captureProbe( SceneCapture& sceneCapture, Scene& scene, const ReflectionProbeComponent& probe, ReflectionProbeFaceSet& outFaceSet )
            {
                outFaceSet             = ReflectionProbeFaceSet{};
                const bool bCannotBake = sceneCapture.getDevice() == nullptr || scene.getObjectManager() == nullptr;
                if ( bCannotBake )
                    return unexpected( Error{ ErrorType::InvalidArgument, "the reflection probe baker is not initialized" } );
                // 찍는 카메라는 찍는 동안만 씬에 둔다. 씬의 경로로 얻은 머티리얼은 게임 루프가 틱마다 올리지만 베이크는 루프 밖이다 — 여기서 올린다.
                editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().initializePending( sceneCapture.getDevice() );
                GameObjectManager& manager       = *scene.getObjectManager();
                GameObject*        pCameraObject = manager.createGameObject( hashed_string( "ReflectionProbeCaptureCamera" ) );
                CameraComponent*   pCamera       = pCameraObject != nullptr ? pCameraObject->addComponent<CameraComponent>() : nullptr;
                if ( pCamera == nullptr )
                {
                    if ( pCameraObject != nullptr )
                        manager.destroyGameObject( pCameraObject );
                    return unexpected( Error{ ErrorType::ExternalFailure, "the capture camera could not be created" } );
                }
                outFaceSet                   = probe.makeFaceSet( editor::EditorSubsystem::getSubsystem<EngineConfig>()._render._reflectionProbeFilterMipCount );
                const float3 capturePosition = outFaceSet._capturePosition;
                pCamera->setFieldOfViewY( MathUtil::kHalfPi );
                pCamera->setNearPlane( ReflectionProbeFaceSet::kCaptureNearPlane );
                pCamera->setFarPlane( ReflectionProbeFaceSet::kCaptureFarPlane );
                Subscription captureCut; // 찍는 동안 다른 컷(시퀀서 미리보기) · 직접 고른 카메라 위에 선다
                manager.getCameraRegistry().setCutCamera( captureCut, pCamera );

                expected<void> captured{};
                for ( uint32 faceIndex = 0; faceIndex < ReflectionProbeAsset::kFaceCount && captured.has_value(); ++faceIndex )
                {
                    ReflectionProbeFaceCapture& face = outFaceSet._arrFace[faceIndex];
                    pCamera->setLocalPosition( capturePosition );
                    pCamera->lookAt( capturePosition + face._forward );
                    manager.flushSceneTransforms();
                    // 접기는 실제로 그린 카메라를 읽는다 - 카메라 오브젝트의 요 · 피치와 먼 면(시야 거리 설정)을 거친 값이다.
                    face._viewProj = pCamera->getViewProjectionMatrix( 1.0f );
                    face._forward  = pCamera->getCameraForward();
                    captured       = captureFace( sceneCapture, scene, *pCamera, face._size, face );
                }
                captureCut.reset();
                manager.destroyGameObject( pCameraObject );
                return captured;
            }
        };
    } // namespace

    expected<void> ReflectionProbeCapture::captureProbes( RenderThread& renderThread, Scene& scene, const vector<ReflectionProbeComponent*>& listProbe,
                                                          vector<ReflectionProbeFaceSet>& outListFaceSet )
    {
        outListFaceSet.clear();
        outListFaceSet.resize( listProbe.size() );
        SceneCapture   sceneCapture;
        expected<void> baked = sceneCapture.initialize( renderThread, editor::EditorSubsystem::getSubsystem<EngineDefaultAssets>()._defaultDeferredPipeline.get() ) ? expected<void>{}
                                                                                                                                                                    : expected<void>{ unexpected( Error{ ErrorType::ExternalFailure, "the capture renderer (deferred pipeline) could not be created" } ) };
        for ( size_t probeIndex = 0; probeIndex < listProbe.size() && baked.has_value(); ++probeIndex )
        {
            const ReflectionProbeComponent* pProbe = listProbe[probeIndex];
            baked                                  = pProbe != nullptr ? ReflectionProbeCaptureInternal::captureProbe( sceneCapture, scene, *pProbe, outListFaceSet[probeIndex] ) : expected<void>{ unexpected( Error{ ErrorType::InvalidArgument, "a reflection probe in the list is null" } ) };
        }
        sceneCapture.shutdown();
        return baked;
    }
} // namespace sw
