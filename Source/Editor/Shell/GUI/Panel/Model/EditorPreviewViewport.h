/**
 * @file EditorPreviewViewport.h
 * @brief 툴 창 안의 미리보기 씬 뷰포트 하나의 Model 입니다. 미리보기 씬, 조명 환경, 오빗 카메라, 렌더 타깃을 함께 가지고 있습니다(ImGui 없음).
 * @details 창(`EditorPreviewPanel`)이 값으로 보관하고, 창마다 하나씩 있습니다. 렌더는 엔진이 씬마다 따로 하므로 활성 씬과 섞이지 않습니다
 *          (`PreviewSceneView` → `RenderPacketBuilder::populateScenePreviews` → `OffscreenSceneRenderers::execute`).
 *          ImGui 에 이미지를 놓고 포인터를 넘기는 쪽은 `EditorPreviewViewportView` 하나입니다.
 *          언리얼의 `FPreviewScene` 과 `FEditorViewportClient`(그리기는 `SEditorViewport`), 유니티의 `PreviewRenderUtility` 에 해당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/SceneKey.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class Scene;
    struct ScenePreviewPolicy;
} // namespace sw

namespace sw::editor
{
    struct EditorPointerState;

    /**
     * @brief 미리보기 씬에 스폰하는 조명 환경 프리셋과 그 뷰의 표시 옵션입니다. 조명은 씬 안의 오브젝트로 스폰하므로 따로 된 "환경" 타입이 없습니다.
     * @note 하늘은 `SkyComponent` 하나다(색은 컴포넌트의 기본값). `_bSky` 를 끄면 배경은 파이프라인의 SceneColor 클리어 색이다.
     */
    struct EditorPreviewEnvironment
    {
        float3    _lightRotation{ 0.863641f, -0.001066f, 0.0f }; ///< 방향광의 로컬 회전(라디안, 피치와 요와 롤 — 피치가 고도다)
        SRGBColor _lightColor{ 1.0f, 0.97f, 0.92f };
        float32   _lightIntensity{ 2.0f };
        float32   _ambient{ 0.35f };
        float32   _floorSize{ 6.0f };    ///< 바닥 평면 한 변(미터)
        float32   _floorHeight{ -0.5f }; ///< 바닥 높이. 지름 1 의 내장 도형을 원점에 두면 바닥에 닿는다
        bool      _bDirectionalLight{ true };
        bool      _bFloor{ true };
        bool      _bSky{ true };   ///< 하늘(`SkyComponent`) — 빈 곳을 그러데이션으로 칠한다
        bool      _bBloom{ true }; ///< 이 뷰에 블룸을 건다(`RenderViewSettings::_bBloom`)
    };

    /**
     * @class EditorPreviewViewport
     * @brief 미리보기 씬 하나를 만들고 정리하며, 보이는 프레임마다 자기 렌더 타깃에 그려 달라고 알리고 그 결과 텍스처를 내줍니다.
     * @details 계약:
     *          - `initialize` 가 씬을 만들고(`SceneSubsystem::createPreviewScene`) 조명 환경을 스폰한다. `shutdown` 이 씬과 타깃을 놓으며, 창이 닫히기 전에 부른다.
     *          - 보이는 프레임에만 `beginImage` → (포인터가 이미지 위면) `processPointerInput` → `submitView` 차례로 부른다(`EditorPreviewViewportView::draw`). 부른 프레임만 호스트에 뷰가 전달되고,
     *            부르지 않은 프레임에는 그리지 않는다. 렌더러도 그 씬의 리소스를 정리한다.
     *          - 카메라는 대상, 거리, 요, 피치로 정하는 오빗 카메라다. 창이 포커스이거나 마우스가 올라가 있으면 왼쪽 끌기로 회전하고 휠로 거리를 바꾼다.
     *          - `setFreeCamera` 로 자유 카메라로 바꿀 수 있다 — 눈 위치와 요 · 피치로 정하고, 왼쪽 끌기는 그 자리에서 둘러보고 휠은 시선 방향으로 움직이며 가운데 끌기는 평행 이동한다.
     *            카메라 프리셋(Fixed · Follow · Dolly) 창처럼 대상 둘레를 돌지 않는 시점을 보일 때 쓴다(`setOrbit`/`frameSphere` 가 오빗으로 되돌린다).
     *          - 결과 이미지는 한 프레임 늦다. 호스트가 다음 엔진 틱에 그리기 때문이다. 처음 열린 프레임은 클리어 색이다.
     */
    class SW_EDITOR_API EditorPreviewViewport
    {
    public:
        /** @brief 궤도 거리 · 피치의 한계입니다. 입력(`processPointerInput`)과 코드가 정한 카메라(`setOrbit` · `setFreeCamera`)가 같이 쓴다. */
        static constexpr float32 kMinDistance = 0.2f;
        static constexpr float32 kMaxPitch    = 1.5f;

        EditorPreviewViewport();
        ~EditorPreviewViewport();

        EditorPreviewViewport( const EditorPreviewViewport& )            = delete;
        EditorPreviewViewport& operator=( const EditorPreviewViewport& ) = delete;

        /** @brief 미리보기 씬과 렌더 타깃 슬롯을 만들고 환경을 스폰합니다. 이미 있으면 true 를 바로 반환합니다. 씬 매니저가 없으면 false 입니다. */
        [[nodiscard]] bool initialize( string_view sceneName, const ScenePreviewPolicy& policy, const EditorPreviewEnvironment& environment );
        /**
         * @brief 다른 쪽이 가진 미리보기 씬 @p scene 을 이 뷰포트로 그립니다(씬은 만들지도 내리지도 않는다 — 렌더 타깃만 잡는다). 이미 씬이 있으면 false 입니다.
         * @details 한 프로세스 재생(`NetSimulationEditorSubsystem`)이 하니스 월드의 씬(`NetSimulationEditorSubsystem::PreviewSceneSource` 가 만든 것)을 창마다 붙인다.
         *          씬을 가진 쪽이 씬을 내리기 전에 이 뷰포트의 `shutdown` 을 부른다.
         */
        [[nodiscard]] bool attachScene( Scene& scene, SceneKey sceneKey );
        /** @brief 렌더 타깃을 놓고, 이 뷰포트가 만든 씬이면 씬도 내립니다(붙인 씬은 그대로 둔다). 여러 번 불러도 됩니다. */
        void shutdown();
        bool isInitialized() const { return _pScene != nullptr; }

        /**
         * @brief 이미지를 @p imagePosition(화면 좌표)에 @p size 로 놓을 프레임을 시작합니다 — 렌더 타깃을 @p size 에 맞추고(다시 만들기 요청) 지난 프레임의 결과 텍스처 id 를 돌려줍니다.
         * @return 타깃이 아직 없거나 @p size 가 1 픽셀 이하이면 nullptr 이고, 이미지 자리도 바꾸지 않습니다. 이때는 이번 프레임을 그리지 않습니다.
         */
        [[nodiscard]] void* beginImage( const float2& imagePosition, const float2& size );
        /** @brief 이미지 위의 포인터로 카메라를 움직입니다 — 왼쪽 끌기 회전, 휠 거리(자유 카메라는 시선 방향 이동), 가운데 끌기 평행 이동. */
        void processPointerInput( const EditorPointerState& pointer );
        /** @brief 지금 카메라로 이 씬의 뷰를 렌더러에 냅니다(이번 프레임 그리기) — 그린 프레임 수를 센다. */
        void submitView();

        /** @brief 미리보기 씬입니다. 없으면 nullptr 입니다. 오브젝트는 이 씬의 매니저로 만듭니다. */
        Scene* getScene() const { return _pScene; }
        /** @brief 그리는 씬의 키입니다(`CaptureReadiness` 가 이 씬의 렌더러를 찾는 열쇠). 씬이 없으면 비어 있습니다. */
        const optional<SceneKey>& getSceneKey() const { return _sceneKey; }
        /** @brief 지금 렌더 타깃 핸들입니다. 스크린샷과 테스트에 씁니다. 없으면 0 입니다. */
        uint64 getRenderTarget() const;
        /** @brief 지금까지 `submitView` 가 호스트에 뷰를 알린 프레임 수입니다. 감시 값과 테스트에 씁니다. */
        uint32 getSubmittedFrameCount() const { return _submittedFrameCount; }
        /**
         * @brief 이 뷰포트의 렌더 타깃을 PNG 바이트로 받을 요청을 넣고 그 표를 돌려줍니다 — 파일을 거치지 않는다(`ScreenshotRequestQueueSubsystem::requestScreenshotPNGBytes`). 끝은 그 표로 `findImageFileResult`, 바이트는 `takeImagePNGBytes` 로 받는다.
         * @details 한 번이라도 그린 뷰포트만 쓸 수 있다. 캐릭터 편집 창의 프리셋 썸네일이 쓴다. @p requestName 은 로그에 남길 이름이다.
         * @return 렌더 타깃이 없거나 아직 그리지 않았거나 요청 이름이 비면 0 이고 아무것도 요청하지 않습니다.
         */
        [[nodiscard]] uint32 requestImagePNGBytes( string_view requestName ) const;
        /** @brief 바이트 요청 표 @p ticket 이 성공했으면 그 PNG 를 @p outPNGBytes 로 옮기고 true 입니다(한 번만 받는다 — 다른 요청의 결과는 표가 달라 읽히지 않는다). */
        [[nodiscard]] static bool takeImagePNGBytes( uint32 ticket, vector<uint8>& outPNGBytes );
        /**
         * @brief 표 @p ticket(`requestImageFile` · `requestImagePNGBytes` 의 반환)의 요청 상태입니다.
         * @details 렌더 스레드 창구(`RenderThread`)를 .cpp 에만 둔다 — 이 헤더를 읽는 에디터 확장(게임 GPU 게이트 안)이 RHI 헤더를 전이로 보지 않게.
         */
        [[nodiscard]] static ScreenshotTicketState findImageFileResult( uint32 ticket );

        /** @brief 오빗 카메라를 정합니다. 각은 라디안입니다. */
        void setOrbit( const float3& target, float32 distance, float32 yaw, float32 pitch );
        /**
         * @brief 자유 카메라로 바꿉니다. @p eye 는 눈 위치, 각은 라디안이며 요 · 피치의 방향 규약은 오빗과 같다(요 0 · 피치 0 이면 -Z 를 본다).
         * @param fieldOfViewY 세로 시야각(라디안). 0 이하이면 지금 값을 둔다.
         */
        void setFreeCamera( const float3& eye, float32 yaw, float32 pitch, float32 fieldOfViewY );
        /** @brief 자유 카메라(`setFreeCamera`)로 보고 있으면 true 입니다. */
        bool isFreeCamera() const { return _bFreeCamera; }
        /** @brief 반지름 @p radius 의 구가 화면에 들어오게 거리를 맞추고 대상을 @p center 로 둡니다. */
        void frameSphere( const float3& center, float32 radius );
        /** @brief 이 비율로 본 오빗 카메라의 뷰-투영 행렬과 눈 위치를 계산합니다. */
        void computeViewProjection( float32 aspectRatio, float4x4& outViewProj, float3& outEye ) const;
        /** @brief 이 비율로 본 오빗 카메라의 뷰 행렬과 투영 행렬을 따로 계산합니다. 기즈모가 씁니다. */
        void computeViewAndProjection( float32 aspectRatio, float4x4& outView, float4x4& outProjection, float3& outEye ) const;
        /** @brief 지난 `beginImage` 가 받은 이미지의 화면 위치와 크기입니다. 그리지 않았으면 크기가 0 입니다. */
        const float2& getImagePosition() const { return _imagePosition; }
        const float2& getImageSize() const { return _imageSize; }
        /** @brief 요 · 피치에서 낸 시선(눈에서 대상으로) · 오른쪽 · 위 단위 벡터입니다(왼손 좌표계). 팬 · 휠 · 축 표시 · 뷰 행렬이 같은 기저를 쓴다. */
        void computeViewBasis( float3& outForward, float3& outRight, float3& outUp ) const;
        /** @brief 오빗 카메라가 대상에서 떨어진 거리입니다. 휠 줌이 바꾸며 감시 값 `Editor.PreviewViewportOrbitDistance` 가 읽습니다. */
        float32 getOrbitDistance() const { return _orbitDistance; }

        /** @brief 환경 프리셋이 바닥을 스폰했으면 true 입니다(바닥 토글을 보일지). */
        bool hasFloor() const;
        /** @brief 환경 바닥을 보이거나 감춥니다(오브젝트를 켜고 끈다). 바닥이 없으면 아무것도 하지 않습니다. */
        void setFloorVisible( bool bVisible );
        /** @brief 환경 프리셋이 하늘을 스폰했으면 true 입니다(하늘 고르기를 보일지). */
        bool hasSky() const;
        /**
         * @brief 환경 하늘을 프리팹 @p prefabPath(HDRI 하늘 — `SkyComponent` 를 뿌리에 든 프리팹)로 바꿉니다. 빈 경로면 기본 그러데이션 하늘입니다.
         * @details 언리얼 `FAdvancedPreviewScene` 의 환경 큐브맵 고르기 자리다. 새 하늘을 만든 뒤 옛 것을 지운다 — 만들지 못하면 옛 하늘이 남고 false 다(오류는 여기서 남긴다). 환경 하늘이 없으면 false 다.
         *          고른 하늘은 `shutdown` 뒤에도 남아 다시 연 씬이 같은 하늘로 선다.
         */
        [[nodiscard]] bool setSkyPrefab( string_view prefabPath );
        /** @brief 고른 하늘 프리팹의 경로입니다. 기본 그러데이션 하늘이면 비어 있습니다. */
        const string& getSkyPrefab() const { return _skyPrefab; }
        /** @brief 이 씬을 다 읽었고 지난 프레임의 그림에 빠진 것이 없으면 true 입니다(`CaptureReadiness` — 주 화면 캡처와 같은 판정). 씬을 훑으므로 필요할 때만 부릅니다. */
        [[nodiscard]] bool isImageReady() const;
        /**
         * @brief 그린 그림이 든 렌더 타깃의 id 를 넘기고 이 뷰포트는 새 타깃을 씁니다. 넘긴 타깃은 받은 쪽이 놓습니다(`EditorUICommand::makeFreePreviewTarget`). 뷰포트가 없으면 0 입니다.
         * @details 렌더한 그림을 읽어 오거나 복사하지 않고 썸네일 텍스처로 쓰는 길이다(`EditorRenderedThumbnailCache`). 뷰를 더 내지 않는 타깃은 마지막 그림을 그대로 든다.
         */
        [[nodiscard]] uint32 takeRenderTarget();
        /** @brief `-gv_editorPreviewScreenshot` 이 있으면 충분히 그린 뒤 이 타깃을 한 번 찍습니다(시나리오 눈 확인). 창의 뷰포트만 부른다 — 썸네일 렌더가 요청을 가로채지 않게. */
        void requestScreenshotIfAsked();
        /**
         * @brief 환경 프리셋(방향광, 바닥, 하늘)을 이 뷰포트의 씬에 오브젝트로 스폰합니다. 프리셋이 청한 것을 모두 만들었으면 true 입니다(청한 것이 없어도 true).
         * @details 씬이 없거나 청한 것을 하나라도 만들지 못하면 오류 로그를 남기고 false 다. 바닥은 핸들로 쥔다(`hasFloor` · `setFloorVisible`) — 이름으로 다시 찾으면 씬의 같은 이름 오브젝트를 집는다. 붙인 씬(`attachScene`)도 이것으로 환경을 더한다.
         */
        [[nodiscard]] bool spawnEnvironment( const EditorPreviewEnvironment& environment );

    private:
        /** @brief 하늘 오브젝트를 만듭니다. @p prefabPath 가 비면 기본 그러데이션입니다. 만들지 못했거나 프리팹 뿌리에 `SkyComponent` 가 없으면 nullptr 이고 남긴 것이 없습니다. */
        static GameObject* spawnSky( GameObjectManager& manager, string_view prefabPath );
        /** @brief 미리보는 대상이 제 하늘을 가졌으면 환경 하늘을 끄고, 없으면 켭니다 — 하늘은 씬에 하나라 둘이면 둘 다 그려지지 않는다(`SkyComponent::tryGetSky`). */
        void syncEnvironmentSky();
        /**
         * @brief 이 뷰포트의 렌더 타깃을 @p path(디스크 경로)에 이미지로 씁니다 — 확장자가 `.png` 면 PNG, 아니면 PPM 입니다(`ScreenshotRequestQueueSubsystem::requestScreenshot`). 파일은 몇 프레임 뒤에 생깁니다.
         * @details 한 번이라도 그린 뷰포트만 쓸 수 있다. 시나리오 눈 확인(`-gv_editorPreviewScreenshot`)이 쓴다.
         * @return 이 요청의 표입니다 — 결과는 `findImageFileResult` 로 읽는다(같은 실행의 다른 요청과 섞이지 않는다). 렌더 타깃이 없거나 아직 그리지 않았거나
         *         경로가 절대 경로가 아니면 0 이고 아무것도 요청하지 않습니다.
         */
        [[nodiscard]] uint32 requestImageFile( const AbsolutePath& path ) const;

    private:
        Scene*             _pScene;
        float2             _imagePosition;
        float2             _imageSize;
        float3             _orbitTarget;
        float3             _freeEye;      ///< 자유 카메라의 눈 위치(`_bFreeCamera` 일 때만 쓴다). 각은 오빗의 요 · 피치를 같이 쓴다
        float3             _framedCenter; ///< 마지막으로 맞춘 대상(`frameSphere`)의 중심. 카메라가 다가가거나 옆으로 가도 먼 면이 대상 뒤쪽을 담는다
        float32            _framedRadius;
        float32            _orbitDistance;
        float32            _orbitYaw;
        float32            _orbitPitch;
        float32            _fieldOfViewY;
        optional<SceneKey> _sceneKey;  ///< 그리는 미리보기 씬. 씬이 없으면 비어 있다
        GameObjectHandle   _floor;     ///< `spawnEnvironment` 가 놓은 바닥(없으면 빈 핸들)
        GameObjectHandle   _sky;       ///< 환경 하늘(없으면 빈 핸들)
        string             _skyPrefab; ///< 고른 하늘 프리팹(비면 기본 그러데이션)
        uint32             _targetID;
        uint32             _submittedFrameCount;
        uint8              _bFreeCamera : 1; ///< 자유 카메라 모드다(`setFreeCamera`)
        uint8              _bOwnsScene  : 1; ///< `initialize` 가 만든 씬이다(`attachScene` 으로 붙인 씬은 거짓 — 내리지 않는다)
        uint8              _bBloom      : 1; ///< 뷰에 블룸을 건다(`initialize` 의 환경 값, `attachScene` 은 켠 채다)
    };
} // namespace sw::editor
