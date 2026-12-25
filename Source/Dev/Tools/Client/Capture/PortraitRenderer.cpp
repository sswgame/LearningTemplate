#include "pch.h"

#include "Dev/Tools/Client/Capture/PortraitRenderer.h"

#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/DevToolsArguments.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Capture/RenderTargetImageFile.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewCollector.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    // `--portrait-size` 범위 밖의 값은 명령줄 `parse` 가 범위 표로 거절한다. 표가 굽기의 범위와 어긋나지 않게 여기서 맞춘다.
    static_assert( DevToolsArguments::kPortraitSize._minValue == static_cast<int32>( PortraitRenderer::kMinSize ) &&
                       DevToolsArguments::kPortraitSize._maxValue == static_cast<int32>( PortraitRenderer::kMaxSize ),
                   "DevToolsArgumentList.xxx 의 PortraitSize 범위는 PortraitRenderer::kMinSize ~ kMaxSize 여야 한다" );

    namespace
    {
        struct PortraitRendererInternal
        {

            /** @brief 첫 픽셀(구석 — 배경)과 RGB 가 다른 픽셀이 하나라도 있으면 true 입니다. 캡처는 계약 포맷 RGBA8 이고 행 사이에 빈틈이 있을 수 있다. */
            static bool hasVisibleSubject( const PortraitCapture& capture )
            {
                const bool bHasPixels = capture._width != 0 && capture._height != 0 && capture._bytes.size() >= static_cast<size_t>( capture._height ) * capture._rowBytes;
                if ( bHasPixels == false )
                    return false;
                const uint8* pCorner = capture._bytes.data();
                for ( uint32 row = 0; row < capture._height; ++row )
                {
                    const uint8* pRow = capture._bytes.data() + static_cast<size_t>( row ) * capture._rowBytes;
                    for ( uint32 column = 0; column < capture._width; ++column )
                    {
                        const uint8* pPixel             = pRow + static_cast<size_t>( column ) * 4u;
                        const bool   bDiffersFromCorner = pPixel[0] != pCorner[0] || pPixel[1] != pCorner[1] || pPixel[2] != pCorner[2];
                        if ( bDiffersFromCorner )
                            return true;
                    }
                }
                return false;
            }

            /** @brief 스튜디오 씬의 그릴 메시(로컬 경계 상자를 월드로 옮긴 것)를 모두 덮는 구(중심과 반지름)입니다. 메시가 없으면 false 입니다. */
            static bool computeSubjectSphere( const SceneIterationKey& key, GameObjectManager& manager, float3& outCenter, float32& outRadius )
            {
                vector<GameObject*> listObject;
                manager.getAllGameObjects( key, listObject );
                AABB bounds = AABB::empty();
                for ( GameObject* pObject : listObject )
                {
                    for ( Component* pComponent : pObject->getComponents() )
                    {
                        const MeshComponent* pMesh = castTo<MeshComponent>( pComponent );
                        if ( pMesh == nullptr || pMesh->getMesh() == nullptr )
                            continue;
                        // 메시의 실제 경계 상자를 월드로 옮긴다. 컴포넌트의 경계 구(단위 상자 반지름일 수 있다)는 사람 모양처럼 좁은 대상을 크게 잡는다.
                        const Mesh& mesh = *pMesh->getMesh();
                        bounds           = bounds.unionWith( AABB{ mesh.getLocalBoundsMin(), mesh.getLocalBoundsMax() }.transformedBy( pMesh->getWorldMatrix() ) );
                    }
                }
                if ( bounds.isValid() == false )
                    return false;
                outCenter = bounds.getCenter();
                outRadius = MathUtil::max( 0.05f, bounds.getSize().getLength() * 0.5f );
                return true;
            }

            /** @brief 읽은 장을 쓰지 않고 들고 있는 바이트의 상한입니다 — 넘으면 그때까지 읽은 장을 쓰고 비운다(큰 장 수백 장이 메모리를 그만큼 올리지 않게). 4096² 장 넷 남짓이다. */
            static constexpr size_t kMaxHeldCaptureBytes = 256 * constant::memory::kBytesPerMegabyte;

            /** @brief 읽은 장을 RGBA8 로 옮겨 DDS · PNG 로 쓰는 병렬 본문입니다. 입력은 const 포인터로만 읽고, 결과는 장마다 `parallelFor` 가 건넨 제 칸에 쓴다. */
            struct WriteJob
            {
                const PortraitCapture* _pCapture{ nullptr };
                const AbsolutePath*    _pBase{ nullptr }; ///< 확장자 앞까지의 쓸 경로

                /** @brief 장 @p index 를 DDS · PNG 로 쓰고, 둘 다 썼으면 제 칸 @p outWritten 에 1 을 씁니다(`parallelFor` 본문). */
                void operator()( uint32 index, uint8& outWritten ) const
                {
                    const PortraitCapture& capture = _pCapture[index];
                    // 행 간격을 풀어 빈틈없는 RGBA8(알파 255)로 — 스크린샷 · 에디터 UI 캡처와 같은 풀기다
                    RHITextureMipSpan layout{};
                    layout._width    = capture._width;
                    layout._height   = capture._height;
                    layout._rowBytes = capture._rowBytes;
                    vector<uint8> rgbaBytes;
                    if ( RenderTargetImageFile::unpackRGBA8( capture._bytes, layout, constant::render::kOffscreenColorFormat, rgbaBytes ) == false )
                    {
                        outWritten = 0;
                        return;
                    }
                    const bool bDDS = ImageFileWriter::writeDDSRGBA8( _pBase[index].appendSuffix( ".dds" ), rgbaBytes, capture._width, capture._height );
                    const bool bPNG = ImageFileWriter::writePNGRGBA8( _pBase[index].appendSuffix( ".png" ), rgbaBytes, capture._width, capture._height );
                    outWritten      = bDDS && bPNG ? 1 : 0;
                }
            };
        };
    } // namespace

    PortraitRenderer::PortraitRenderer()
        : _capture{}
        , _services{}
    {
    }

    PortraitRenderer::~PortraitRenderer()
    {
        shutdown();
    }

    bool PortraitRenderer::initialize( RenderThread& renderThread, const SceneEngineSubsystems& services )
    {
        shutdown();
        if ( services._pAssetManager == nullptr || services._pDefaultAssets == nullptr )
        {
            SW_LOG_ERROR_ID( "PortraitRenderer.PortraitSceneSubsystemsNo", "Portrait: the scene subsystems have no asset manager or default assets" );
            return false;
        }
        _services = services;
        // 포워드 파이프라인이다. TAA 가 없어(시간 누적 없음) 한 장으로 끝나는 이미지다.
        return _capture.initialize( renderThread, services._pDefaultAssets->_defaultForwardPipeline.get() );
    }

    void PortraitRenderer::shutdown()
    {
        _capture.shutdown();
        _services = SceneEngineSubsystems{};
    }

    bool PortraitRenderer::renderPrefab( const PortraitRequest& request, PortraitCapture& outCapture )
    {
        outCapture               = PortraitCapture{};
        const bool bCannotRender = _capture.getDevice() == nullptr || request._prefabPath.empty();
        if ( bCannotRender )
            return false;

        // 스튜디오: 씬 매니저에 등록하지 않는 씬이라 틱하지 않고 게임 화면에 나오지 않는다.
        AssetManager&      assetManager = *_services._pAssetManager;
        Scene              studio( "PortraitRenderer", _services );
        GameObjectManager* pManager = studio.getObjectManager();
        GameObject*        pSubject = assetManager.getAssetCache<PrefabCache>().spawn( pManager, request._prefabPath, SpawnLifetime::Persistent, "PortraitSubject" );
        if ( pSubject == nullptr )
        {
            SW_LOG_ERROR_ID( "PortraitRenderer.PortraitPrefabCouldNot", "Portrait: prefab '%#' could not be spawned", request._prefabPath.c_str() );
            return false;
        }
        // 스튜디오는 틱하지 않으므로 게임 루프가 프레임마다 하는 일을 여기서 차례로 한다 — 스폰이 건 에셋(메시 · 텍스처) 일을 끝내고(`finishPendingAssetJobs`),
        // 도착한 메시를 컴포넌트에 넣고(씬 프레임의 `AssetArrival` 단계), 경로로 얻은 머티리얼을 초기화한다(게임 스레드 — 상수 버퍼는 렌더 스레드의 프록시가 만든다).
        // 앞의 둘을 빼면 비동기 메시(`.mesh` 경로)를 쓰는 프리팹이 "그릴 메시 없음" 으로 진다(`Bake.Portraits`).
        assetManager.finishPendingAssetJobs();
        pManager->getPrimitiveRegistry().finishTimedAssetWaits(); // 스튜디오는 시간을 흘리지 않는다 - 도착한 메시의 등장 디더를 끝내 다 나타난 모습을 찍는다
        assetManager.getAssetCache<MaterialCache>().initializePending( _capture.getDevice() );
        float3  center{};
        float32 radius = 1.0f;
        if ( PortraitRendererInternal::computeSubjectSphere( DevSceneIterationAccess::getKey(), *pManager, center, radius ) == false )
        {
            SW_LOG_ERROR_ID( "PortraitRenderer.PortraitPrefabNoMesh", "Portrait: prefab '%#' has no mesh to draw", request._prefabPath.c_str() );
            return false;
        }

        // 카메라: 대상 정면(+Z) 쪽에서 요와 피치만큼 돌아 경계 구가 시야각 안에 들도록 물러난다.
        const float32    fieldOfViewY = MathUtil::clamp( request._fieldOfViewY, 0.1f, 2.5f );
        const float32    distance     = radius * MathUtil::max( 1.0f, request._padding ) / MathUtil::sin( fieldOfViewY * 0.5f );
        const float3     toCamera{ MathUtil::sin( request._yaw ) * MathUtil::cos( request._pitch ), MathUtil::sin( request._pitch ),
                                   MathUtil::cos( request._yaw ) * MathUtil::cos( request._pitch ) };
        GameObject*      pCameraObject = pManager->createGameObject( hashed_string( "PortraitCamera" ) );
        CameraComponent* pCamera       = pCameraObject != nullptr ? pCameraObject->addComponent<CameraComponent>() : nullptr;
        if ( pCamera == nullptr )
            return false;
        pCamera->setFieldOfViewY( fieldOfViewY );
        pCamera->setNearPlane( MathUtil::max( 0.01f, distance - radius * 2.0f ) );
        pCamera->setFarPlane( distance + radius * 2.0f );
        pCamera->setLocalPosition( center + toCamera * distance );
        pCamera->lookAt( center );
        studio.setActiveGameCamera( pCamera );

        // 조명: 카메라 쪽 위에서 비스듬히 오는 키 라이트 하나와 환경광이다. 스튜디오의 빛만 대상에 닿는다. 요 0 의 키 라이트 방향을
        // 카메라와 같은 요만큼 돌린다.
        GameObject*                pLightObject = pManager->createGameObject( hashed_string( "PortraitKeyLight" ) );
        DirectionalLightComponent* pKeyLight    = pLightObject != nullptr ? pLightObject->addComponent<DirectionalLightComponent>() : nullptr;
        if ( pKeyLight != nullptr )
        {
            pKeyLight->setLocalLightDirection( DirectionalLightComponent::kSlantedKeyDirection );
            pKeyLight->setLocalRotation( pKeyLight->getLocalRotation() + float3{ 0.0f, request._yaw, 0.0f } ); // 요는 마지막에 도는 축이라 더하면 된다
            pKeyLight->setIntensity( 2.2f );
            pKeyLight->setAmbient( 0.35f );
        }

        // 스튜디오 씬 → 패킷은 게임 스레드가, 그리기 · 읽기는 렌더 스레드가 한다(`SceneCapture`).
        pManager->flushSceneTransforms(); // 방금 둔 카메라 · 빛의 월드 행렬을 시점을 구하기 전에 반영한다
        SceneCaptureRequest capture{};
        capture._view._settings       = RenderViewCollector::makeMainSettings( pCamera, RenderViewCollector::kCaptureAutoScale );
        capture._view._viewProj       = pCamera->getViewProjectionMatrix( RenderViewCollector::computeAspect( capture._view._settings, request._width, request._height ) );
        capture._view._cameraPosition = pCamera->getCameraPosition();
        capture._view._width          = request._width;
        capture._view._height         = request._height;
        capture._clearColor           = request._backgroundColor;
        SceneCaptureResult result;
        if ( _capture.capture( studio, capture, result ) == false )
        {
            SW_LOG_ERROR_ID( "PortraitRenderer.PortraitRenderingFailed", "Portrait: rendering '%#' failed", request._prefabPath.c_str() );
            return false;
        }
        outCapture._bytes               = std::move( result._bytes );
        const RHITextureMipSpan& layout = result._layout;
        // 옮기기 · 쓰기는 여기서 하지 않는다 - GPU 가 없어도 되는 CPU · IO 일이라 부른 쪽이 워커에 맡긴다(`RenderTargetImageFile::unpackRGBA8`).
        outCapture._width    = layout._width;
        outCapture._height   = layout._height;
        outCapture._rowBytes = layout._rowBytes;
        // 대상이 한 픽셀도 보이지 않는 사진(전부 배경색)은 실패다 — 성공으로 쓰면 빈 썸네일이 조용히 남는다(등장 디더 · 시점 결함이 그렇게 숨었다).
        if ( PortraitRendererInternal::hasVisibleSubject( outCapture ) == false )
        {
            SW_LOG_ERROR_ID( "PortraitRenderer.PortraitRenderedOnlyBackground", "Portrait: '%#' rendered only the background - the subject is not visible", request._prefabPath.c_str() );
            return false;
        }
        return true;
    }

    bool PortraitRenderer::renderPrefabList( RenderThread& renderThread, const SceneEngineSubsystems& services, string_view prefabList, const AbsolutePath& outputFolder, uint32 size )
    {
        if ( prefabList.empty() )
            return false;
        if ( size < kMinSize || size > kMaxSize )
        {
            SW_LOG_ERROR_ID( "PortraitRenderer.PortraitSizeOutOfRange", "초상화 크기 %# 가 %#..%# 밖이다", size, kMinSize, kMaxSize );
            return false;
        }
        const expected<vector<string>> parsedList = parsePrefabList( prefabList );
        if ( parsedList.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PortraitRenderer.PrefabListRejected", "초상화 목록을 굽지 않는다: %#", parsedList.error() );
            return false;
        }
        const AbsolutePath folder = outputFolder.empty() ? ProcessRoots::get()._output.join( "Portraits" ) : outputFolder;

        // 그리기 · 읽기(GPU)는 이 스레드가 차례로 하고, 옮기기(RGBA8) · 인코딩 · 쓰기(DDS · PNG)는 읽은 장이 상한(`kMaxHeldCaptureBytes`)에 닿거나 끝나면 장마다 워커가 제 칸에 한다(`WriteJob`).
        PortraitRenderer        portrait;
        bool                    bAllSucceeded = portrait.initialize( renderThread, services );
        vector<PortraitCapture> listCapture;
        vector<string>          listPath;
        size_t                  heldBytes   = 0;
        const auto              flushWrites = [&]()
        {
            vector<AbsolutePath> listBase;
            listBase.reserve( listPath.size() );
            for ( const string& path : listPath )
            {
                listBase.push_back( folder.join( makeFileStem( path ) ).appendSuffix( ".portrait" ) );
            }
            vector<uint8>                            listWritten( listCapture.size(), 0 ); // 장마다 제 칸(워커가 쓴다) - 아래 직렬 단계가 정해진 차례로 모은다
            const PortraitRendererInternal::WriteJob job{ listCapture.data(), listBase.data() };
            engine::parallelFor( span<uint8>( listWritten ), ParallelSchedule::byCost(), job );
            for ( size_t index = 0; index < listCapture.size(); ++index )
            {
                bAllSucceeded = bAllSucceeded && listWritten[index] != 0;
                SW_LOG_INFO_ID( "PortraitRenderer.PortraitDdsPngX", "Portrait '%#' -> %#.dds / .png (%#x%#)", listPath[index].c_str(), listBase[index].c_str(), listCapture[index]._width, listCapture[index]._height );
            }
            listCapture.clear();
            listPath.clear();
            heldBytes = 0;
        };
        for ( const string& path : *parsedList )
        {
            if ( bAllSucceeded == false )
                continue;
            PortraitRequest request;
            request._prefabPath = path;
            request._width      = size;
            request._height     = request._width;
            PortraitCapture capture;
            if ( portrait.renderPrefab( request, capture ) == false )
            {
                bAllSucceeded = false;
                continue;
            }
            heldBytes += capture._bytes.size();
            listCapture.push_back( std::move( capture ) );
            listPath.push_back( path );
            if ( heldBytes >= PortraitRendererInternal::kMaxHeldCaptureBytes )
                flushWrites();
        }
        portrait.shutdown();
        flushWrites();
        return bAllSucceeded;
    }

    expected<vector<string>> PortraitRenderer::parsePrefabList( string_view prefabList )
    {
        // 장은 묶음마다 워커가 제 칸에 쓴다 — 줄기가 같은 두 장은 같은 파일에 함께 쓰거나 뒤 묶음이 앞 장을 덮는다. 목록 전체를 그리기 전에 본다.
        vector<string>        listPath;
        unordered_set<string> uniqueStem;
        for ( const string_view path : StringUtil::split( prefabList, ",", StringUtil::kSplitTrimDropEmpty ) )
        {
            if ( uniqueStem.insert( string( makeFileStem( path ) ) ).second == false )
                return unexpected( Error{ ErrorKind::AlreadyExists, "another prefab in the list has the same portrait file name", path } );
            listPath.emplace_back( path );
        }
        return listPath;
    }

    string_view PortraitRenderer::makeFileStem( string_view prefabPath )
    {
        const string_view stem = PathUtil::getFileNamePart( prefabPath );
        return stem.substr( 0, stem.find( '.' ) );
    }
} // namespace sw
