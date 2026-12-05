/**
 * @file CameraComponent.h
 * @brief 렌더용 뷰/투영 행렬을 만드는 SceneComponent 입니다.
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Radians.h"

#include "Engine/Graphics/View/CameraDepthOfFieldValues.h"
#include "Engine/Graphics/View/PostProcessValues.h"
#include "Engine/Object/Component/SceneComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct SceneViewQuery;

    /**
     * @brief 카메라 역할(용도)입니다. `Game` 은 플레이어 시점 후보이고, `Custom` 은 직접 고르거나 뷰 타깃으로 바꿀 때만 쓰는 보조 카메라입니다.
     *        `Capture` 는 자기 출력(렌더 텍스처 또는 화면 사각형)으로만 그리며 플레이어 시점으로 뽑히지 않습니다. `Viewport` 는 엔진 밖의 도구가 소유한 뷰포트 카메라입니다(유니티의 `CameraType.SceneView` 에 해당).
     *        `Viewport` 카메라는 게임 시점 후보가 아니고, 씬 파일에 저장되지 않으며, 추가 뷰 수집에서 빠집니다. 그 역할을 주는 것은 도구 쪽입니다.
     */
    ENUM()
    enum class CameraRole : uint8
    {
        Game     = 0, ///< 플레이 중에 활성(플레이어 시점 후보)
        Viewport = 1, ///< 도구 뷰포트 카메라다. 씬에 저장하지 않고 추가 뷰로 수집하지 않는다
        Custom   = 2, ///< 보조 카메라다. 직접 고르거나 뷰 타깃으로 바꿀 때만 쓴다
        Capture  = 3, ///< 캡처 카메라다. 자기 출력(`CameraRenderOutput`)으로만 그린다(CCTV, 백미러, 미니맵)
    };

    /** @brief 카메라가 그린 이미지가 가는 곳입니다. */
    ENUM()
    enum class CameraOutputTarget : uint8
    {
        MainView = 0,  ///< 주 시점이다. 활성 게임 카메라면 화면 전체(사각형을 주면 그 안)에 그리고, 아니면 그리지 않는다
        ScreenRect,    ///< 화면의 사각형이다(분할 화면, PiP). 주 시점 위에 겹쳐 그린다
        RenderTexture, ///< 렌더 텍스처(`rendertarget/<이름>`)다. 머티리얼이 텍스처로 읽는다(CCTV 모니터, 백미러, 미니맵)
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 카메라의 출력 설정입니다. 어디로(화면 사각형, 렌더 텍스처), 얼마나 자주(갱신 주기), 얼마나 크게(해상도 배율), 무엇을 끄고(그림자, 후처리),
     *        언제만(모니터가 화면에 충분히 크게 보일 때) 그릴지 정합니다. 언리얼의 SceneCapture2D, 유니티의 `Camera.targetTexture` 와 `Camera.rect` 에 해당합니다.
     * @details 렌더 텍스처 경로는 `rendertarget/` 로 시작한다(`TextureCache` 가 그 경로를 렌더 타깃으로 만든다). 머티리얼의 텍스처 프로퍼티나
     *          `MaterialInstance::setTextureParameter` 에 같은 경로를 적으면 그 이미지를 읽는다.
     */
    REFLECT()
    struct SW_API CameraRenderOutput
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Screen rectangle (x, y, width, height as 0..1 of the output, top-left origin) for MainView / ScreenRect" )
        float4 _screenRect{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Render texture path (rendertarget/<name>) for RenderTexture" )
        hashed_string _renderTexture{}; ///< 뷰 수집이 프레임마다 읽는다 — 글로 두면 렌더 텍스처 카메라마다 프레임마다 intern 했다
        PROPERTY( Min = 1, Max = 8192, Tooltip = "Render texture width", Meta = "Units=px" )
        uint32 _renderTextureWidth{ 256 };
        PROPERTY( Min = 1, Max = 8192, Tooltip = "Render texture height", Meta = "Units=px" )
        uint32 _renderTextureHeight{ 256 };
        PROPERTY( Min = 0.1, Max = 2.0, Tooltip = "Internal resolution as a multiple of the output size" )
        float32 _resolutionScale{ 1.0f };
        /**
         * @brief 정수 업스케일 배율입니다(0 = 끔). N 이면 화면 사각형 픽셀 / N 으로 그리고 점 샘플로 N 배 키워 가운데에 놓습니다(남는 띠는 검다).
         * @details 픽셀 아트의 Upscale Render Texture(유니티 Pixel Perfect Camera)입니다. 켜면 해상도 배율은 보지 않습니다. `PixelPerfectCameraComponent` 가
         *          고른 배율을 여기에 적습니다. MainView · ScreenRect 만 받습니다(렌더 텍스처는 자기 크기에 그린다).
         */
        PROPERTY( Min = 0, Max = 16, Tooltip = "Integer upscale: render at output / N and enlarge N times with point sampling (0 = off)" )
        uint32 _upscaleZoom{ 0 };
        PROPERTY( Min = 0.0, Tooltip = "Renders per second; 0 renders every frame", Units = Hz )
        float32 _updateRate{ 0.0f };
        PROPERTY( Tooltip = "Object whose bounds must be seen on screen (main view or a screen-rect view) for this view to render (a CCTV monitor); empty always renders, a destroyed object never" )
        GameObjectHandle _visibilityObject{};
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Smallest on-screen size of the visibility object (bounds diameter / screen height) for this view to render; 0 renders whenever it is in view" )
        float32 _minScreenSize{ 0.0f };
        PROPERTY( Tooltip = "Where the picture goes" )
        CameraOutputTarget _target{ CameraOutputTarget::MainView };
        PROPERTY( Tooltip = "Draw shadows in this view" )
        bool _bShadows{ true };
        PROPERTY( Tooltip = "Apply post effects (bloom, outline, tonemap, TAA) in this view" )
        bool _bPostProcess{ true };
        /** @brief 이 카메라가 보는 렌더 레이어입니다(비트 n = 레이어 n, 그릴 것의 `PrimitiveRenderFlags::_renderLayerMask` 와 겹쳐야 보인다). 유니티 Camera.cullingMask 자리이고 기본은 모든 레이어다. */
        PROPERTY( Tooltip = "Render layers this camera sees (bit n = layer n, layers 0..23); a mesh is drawn, and casts shadows, in this view only when its render layers overlap" )
        uint32 _renderLayerMask{ 0xFFFFFFFFu };
    };
} // namespace sw

namespace sw
{
    /** @brief 카메라 컷 표시를 읽는 쪽입니다. 읽는 쪽마다 표시가 따로라 한 쪽이 읽어도 다른 쪽의 표시는 남습니다. */
    enum class CameraCutReader : uint8
    {
        Render, ///< 렌더 뷰를 만드는 쪽(`RenderViewCollector`) — 시간 누적(TAA 기록)을 버린다
        Follow, ///< 이 카메라를 뷰 타깃으로 따라가는 카메라 매니저 — 자기 화면도 끊는다
        Count
    };

    /**
     * @class CameraComponent
     * @brief GameObject 에 붙는 카메라입니다. 트랜스폼은 SceneComponent 에서 가져옵니다.
     */
    REFLECT( Category = "Camera", DisplayName = "Camera Component", Tooltip = "Perspective / Orthographic Viewport Camera", Meta = "Icon=Camera, IconColor=Camera, Billboard" )
    class SW_API CameraComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kDefaultFOVY = 0.70f;
        /** @brief 세로 화각의 범위(라디안)입니다. `_fovY` PROPERTY 의 Min · Max(도)와 같은 값이다. 0 이하 · π 이상은 투영 행렬이 뒤집히거나 무한이 된다. */
        static constexpr float32 kMinFOVY            = 5.7f * MathUtil::kDegreeToRadian;
        static constexpr float32 kMaxFOVY            = 179.9f * MathUtil::kDegreeToRadian;
        static constexpr float32 kDefaultNearZ       = 0.1f;
        static constexpr float32 kDefaultFarZ        = 100.0f;
        static constexpr float32 kDefaultOrthoHeight = 10.0f;

        /** @brief 기본 카메라를 만듭니다. */
        CameraComponent();

        /**
         * @brief 그 이름의 오브젝트에 카메라가 있게 하고(없으면 오브젝트와 컴포넌트를 만듭니다) 역할, 위치, 시선, 기본 렌즈를 맞춥니다.
         * @details 엔진의 기본 게임 카메라(`Scene::pickActiveGameCamera`)와 도구의 뷰포트 카메라가 함께 쓴다(기본 렌즈 값
         *          `kDefaultFOVY`, `kDefaultNearZ`, `kDefaultFarZ` 를 리터럴로 다시 적지 않게 하려는 것이다).
         * @return 매니저가 없거나 만들 수 없으면(틱 중에는 `addComponent` 가 지연된다) nullptr 입니다.
         */
        static CameraComponent* getOrCreateNamed( GameObjectManager* pObjectManager, hashed_string objectName, CameraRole role,
                                                  const float3& position, const float3& lookTarget );
        /** @brief 기본 소멸자입니다. */
        ~CameraComponent() override = default;

        /** @brief 씬에 붙을 때 카메라 레지스트리에 자기를 등록합니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 씬에서 떨어질 때 등록을 해제합니다. */
        void onUnregister( GameObjectManager& manager ) override;
        /**
         * @brief 상태 해시에 리플렉션 상태 칸만 접고 트랜스폼은 접지 않습니다.
         * @details 카메라 자리는 시뮬레이션 상태(폰 · 이동 컴포넌트)에서 매 프레임 다시 내는 연출이다. 리플레이의 자유 시점 · 사진 모드처럼 시뮬레이션을 건드리지 않고
         *          카메라만 바꾸는 일이 기록과의 갈라짐으로 잡히지 않게 한다(언리얼 데모 재생의 관전 카메라도 재생 상태 밖이다).
         */
        void foldStateHash( Hasher& inoutBuilder ) const override;

        /** @brief 카메라 역할을 설정합니다. */
        void setRole( CameraRole role );
        /** @brief 카메라 역할을 반환합니다. */
        CameraRole getRole() const { return _role; }

        /** @brief @p fovRadians 가 `[kMinFOVY, kMaxFOVY]` 안인지입니다(NaN 은 밖). 키 · 프리셋 데이터를 읽을 때 같은 범위로 거절한다. */
        static constexpr bool isFieldOfViewYInRange( float32 fovRadians ) { return kMinFOVY <= fovRadians && fovRadians <= kMaxFOVY; }
        /** @brief 수직 시야각(라디안)을 설정합니다. 범위(`isFieldOfViewYInRange`) 밖이면 오류를 남기고 지금 값을 둡니다. 시퀀스 렌즈 키 · 카메라 포즈 · 에디터가 모두 이 길로 쓴다. */
        void setFieldOfViewY( float32 fovRadians );
        /** @brief 수직 시야각(라디안)을 반환합니다. */
        float32 getFieldOfViewY() const { return _fovY.radians(); }

        /** @brief 근평면을 설정합니다. */
        void setNearPlane( float32 nearZ ) { _nearZ = nearZ; }
        /** @brief 근평면을 반환합니다. */
        float32 getNearPlane() const { return _nearZ; }

        /** @brief 원평면을 설정합니다. */
        void setFarPlane( float32 farZ ) { _farZ = farZ; }
        /** @brief 원평면을 반환합니다. */
        float32 getFarPlane() const { return _farZ; }

        /** @brief 직교 투영 높이를 설정합니다. */
        void setOrthoHeight( float32 height ) { _orthoHeight = height; }
        /** @brief 직교 투영 높이를 반환합니다. */
        float32 getOrthoHeight() const { return _orthoHeight; }

        /** @brief 직교 투영 여부를 설정합니다. */
        void setOrthographic( bool bOrtho ) { _bOrthographic = bOrtho; }
        /** @brief 직교 투영인지 반환합니다. */
        bool isOrthographic() const { return _bOrthographic; }

        /** @brief 우선순위를 설정합니다. */
        void setPriority( int32 priority );
        /** @brief 우선순위를 반환합니다. */
        int32 getPriority() const { return _priority; }

        /** @brief 월드 공간 타깃을 바라봅니다(로컬 회전을 갱신합니다). */
        void lookAt( const float3& target, const float3& up = float3( 0.0f, 1.0f, 0.0f ) );

        /** @brief 뷰 행렬을 반환합니다. */
        float4x4 getViewMatrix() const;
        /** @brief 투영 행렬을 반환합니다. */
        float4x4 getProjectionMatrix( float32 aspectRatio ) const;
        /** @brief 뷰-투영 행렬을 반환합니다. */
        float4x4 getViewProjectionMatrix( float32 aspectRatio ) const;

        /**
         * @brief 이 카메라의 질의(절두체 안인가 · 화면 크기 · 월드 ↔ 화면)를 만듭니다. 그린 뷰와 같게 물으려면 @p aspectRatio 에 `getDrawnAspect()` 를 넘깁니다.
         * @details 언리얼 `FSceneView` · 유니티 `Camera.WorldToScreenPoint` 자리다. 한 프레임 안에서 여러 번 물을 때는 하나를 만들어 다시 쓴다(역행렬을 한 번 구한다).
         */
        SceneViewQuery makeViewQuery( float32 aspectRatio ) const;
        /**
         * @brief 오브젝트의 렌더 경계(`PrimitiveComponent::computeObjectRenderBounds`)가 @p view 의 절두체에 걸치면 true 입니다. 렌더 경계가 없으면 false 입니다.
         * @details 기하만 본다 — 가림 · 렌더러가 실제로 그렸는지(언리얼 `WasRecentlyRendered`, 유니티 `Renderer.isVisible`)는 보지 않는다. GPU 컬링과 같은 평면 · 같은 구다.
         */
        [[nodiscard]] static bool isObjectInFrustum( const SceneViewQuery& view, const GameObject& object );
        /** @brief 오브젝트 렌더 경계의 화면 크기(지름 / 화면 높이)입니다. 절두체 밖이거나 렌더 경계가 없으면 0 — LOD 와 같은 식입니다. */
        [[nodiscard]] static float32 computeObjectScreenSize( const SceneViewQuery& view, const GameObject& object );

        /** @brief 카메라가 그리는 눈의 월드 위치입니다. 월드 위치에 그리기 전용 오프셋(`setViewOffset`)을 더한 것이며, 뷰 행렬이 이 점을 씁니다. */
        float3 getCameraPosition() const { return getWorldPosition() + _viewOffset; }
        /**
         * @brief 그리기에만 쓰는 눈 위치 오프셋(월드)입니다. 트랜스폼은 그대로 둡니다. 저장하지 않습니다.
         * @details 픽셀 퍼펙트 카메라가 눈을 화면 픽셀 격자에 붙일 때 쓴다(`PixelPerfectCameraComponent`). 트랜스폼을 반올림하면 감쇠로 따라가는
         *          카메라가 반 픽셀 아래의 움직임을 영영 잃어 멈춘다. 그래서 그리는 눈만 옮긴다(유니티도 렌더 직전에만 붙인다).
         */
        void setViewOffset( const float3& offset ) { _viewOffset = offset; }
        /** @brief 그리기 전용 눈 위치 오프셋입니다. */
        const float3& getViewOffset() const { return _viewOffset; }
        /** @brief 카메라가 보는 방향(월드, 정규화)입니다. 로컬 +Z 를 월드 회전으로 돌린 것이며 뷰 행렬과 같은 축입니다. */
        float3 getCameraForward() const;

        /**
         * @brief 이 카메라가 마지막으로 그린 뷰의 가로세로 비입니다(그리는 크기 기준 — 분할 화면 칸 · 세로 화면 · 렌더 텍스처). 그린 적이 없으면 0 입니다. 저장하지 않습니다.
         * @details 렌더 뷰를 모으는 쪽(주 시점 `RenderPacketViewSetup`, 추가 뷰 `RenderViewCollector`)이 뷰-투영을 만들 때 쓴 비를 적는다(게임 스레드).
         *          게임 쪽이 같은 비로 투영해야 할 때(대기 뷰의 LOD 미리 보기) 비를 짐작하지 않고 이 값을 읽는다.
         */
        float32 getDrawnAspect() const { return _drawnAspect; }
        /** @brief 이 카메라로 그린 뷰의 가로세로 비를 적습니다(렌더 뷰 수집만 부른다). */
        void setDrawnAspect( float32 aspect ) { _drawnAspect = aspect; }

        /** @brief 출력 설정(렌더 텍스처, 화면 사각형, 갱신 주기, 끌 기능)입니다. */
        const CameraRenderOutput& getRenderOutput() const { return _renderOutput; }
        /** @brief 출력 설정을 바꿉니다. 렌더 텍스처면 그 크기를 텍스처 캐시에 알립니다. */
        void setRenderOutput( const CameraRenderOutput& output );

        /** @brief 이 카메라의 후처리 값(노출 · 블룸 배율 · 비네트 · 채도 · 대비 · 레터박스)입니다. 렌더 뷰가 이 값을 렌더러로 나릅니다. */
        const PostProcessValues& getPostProcess() const { return _postProcess; }
        /** @brief 후처리 값을 바꿉니다. 카메라 프리셋 · 블렌드를 쓰는 게임은 포즈가 매 프레임 씁니다(`CameraPose::applyToCamera`). */
        void setPostProcess( const PostProcessValues& values ) { _postProcess = values; }

        /** @brief 이 카메라의 피사계 심도 렌즈 값(초점 거리 · 조리개)입니다. 렌더 뷰가 이 값을 렌더러로 나릅니다. */
        const CameraDepthOfFieldValues& getDepthOfField() const { return _depthOfField; }
        /** @brief 피사계 심도 렌즈 값을 바꿉니다. 카메라 프리셋 · 블렌드를 쓰는 게임은 포즈가 매 프레임 씁니다(`CameraPose::applyLensToCamera`). */
        void setDepthOfField( const CameraDepthOfFieldValues& values ) { _depthOfField = values; }
        /**
         * @brief 카메라 가림 구멍입니다(xy 원 중심 — 뷰 UV, 왼쪽 위 원점, z 반지름 · w 가장자리 폭 — 화면 높이 비율). 반지름 0 이면 없습니다. 저장하지 않습니다.
         * @details 카메라 디렉터의 `<Occlusion mode="Hole">` 이 대상의 화면 자리를 포즈(`CameraPose::_occlusionHole`)에 실어 프레임마다 쓰고, 렌더 뷰가 패스 상수 `g_CameraOcclusionHole` 로 나른다.
         *          그 카메라를 뷰 타깃으로 따라가는 카메라 매니저의 카메라도 포즈로 같은 값을 받는다.
         *          구멍 방식으로 표시된 메시(`MeshComponent::setCameraFade`)만 이 원 안에서 디더로 지워진다.
         */
        const float4& getOcclusionHole() const { return _occlusionHole; }
        void          setOcclusionHole( const float4& hole ) { _occlusionHole = hole; }

        /**
         * @brief 렌즈 시프트(투영 중심을 화면 크기 비율만큼 옮기는 값)입니다. +x 는 보는 곳을 오른쪽으로, +y 는 위로 옮긴다(유니티 `Camera.lensShift`).
         * @details 투영 행렬(`getProjectionMatrix`)이 비대칭이 되므로 뷰-투영을 쓰는 모든 곳(렌더 뷰 · 컬링 절두체 · 피킹 · 월드 UI)이 같은 값을 본다.
         *          건축 사진의 시프트 렌즈처럼 카메라를 기울이지 않고 위를 더 보게 해 세로선이 모이지 않는다.
         */
        const float2& getLensShift() const { return _lensShift; }
        /** @brief 렌즈 시프트를 바꿉니다. 카메라 프리셋 · 블렌드를 쓰는 게임은 포즈가 매 프레임 씁니다(`CameraPose::applyLensToCamera`). */
        void setLensShift( const float2& shift ) { _lensShift = shift; }

        /**
         * @brief 이 카메라의 화면이 이번 프레임에 끊어 바뀌었다고 표시합니다(언리얼의 `bCameraCut`). 렌더러가 시간 누적(TAA 기록)을 버립니다.
         * @details 블렌드 없는 프리셋과 뷰 타깃 전환이 부른다(게임 스레드, 틱 또는 틱 뒤 큐). 컷은 세운 씬 프레임 번호(`GameObjectManager::getUpdateCount`)와
         *          세운 차례를 갖고, 읽는 쪽(`CameraCutReader`)마다 마지막으로 본 차례를 따로 적는다. 그래서 소비자가 몇이든 각자 한 번씩 이 컷을 보고,
         *          읽는 쪽이 없는 채로 두 프레임이 지난 컷은 저절로 무효가 되어 나중에 이 카메라를 잡는 쪽이 가짜 컷을 보지 않는다(프레임 훅이 필요 없다).
         */
        void markCut();
        /**
         * @brief 이 읽는 쪽이 아직 보지 않은 컷이 있으면 true 로 보고 본 것으로 적습니다. 다른 읽는 쪽의 기록은 건드리지 않습니다.
         * @details 컷을 세운 프레임과 그다음 프레임까지 유효하다 — 렌더 뷰는 같은 프레임 끝(패킷)에, 뷰 타깃을 따르는 매니저는 다음 프레임 틱에 읽는다.
         */
        bool consumeCut( CameraCutReader reader );

    private:
        /** @brief 렌더 텍스처 출력이면 그 크기를 텍스처 캐시에 알립니다(엔진 범위의 `IRenderTargetDeclarationSink` — 텍스처 캐시가 그 타입으로 걸린다). */
        void declareRenderTexture() const;
        /** @brief 선택 규칙의 입력(역할 · 우선순위 · 출력 대상)이 바뀐 것을 소속 레지스트리의 변경 일련번호에 알립니다(`CameraRegistry::getRegistrySerial`). */
        void recordSelectionInputChanged() const;

    private:
        PROPERTY( Category = "Projection", DisplayName = "Field Of View", Tooltip = "Vertical FOV", Min = 5.7, Max = 179.9 )
        Radians _fovY{ Radians::fromRadians( kDefaultFOVY ) };
        PROPERTY( Category = "Clipping", DisplayName = "Near Plane", Tooltip = "Near clipping distance", Min = 0.01, Max = 1000.0, Units = m )
        float32 _nearZ{ kDefaultNearZ };
        PROPERTY( Category = "Clipping", DisplayName = "Far Plane", Tooltip = "Far clipping distance", Min = 1.0, Max = 100000.0, Units = m )
        float32 _farZ{ kDefaultFarZ };
        PROPERTY( Category = "Projection", DisplayName = "Ortho Height", Tooltip = "Orthographic view height", Min = 0.1, Max = 1000.0 )
        float32              _orthoHeight{ kDefaultOrthoHeight };
        SW_TRANSIENT float3  _viewOffset;  ///< 그리기 전용 눈 위치 오프셋(월드). 저장하지 않습니다
        SW_TRANSIENT float32 _drawnAspect; ///< 마지막으로 그린 뷰의 가로세로 비(0 은 그린 적 없음). 저장하지 않습니다
        PROPERTY( Category = "General", DisplayName = "Priority", Tooltip = "Camera selection priority" )
        int32 _priority{ 0 };
        PROPERTY( Category = "General", DisplayName = "Role", Tooltip = "Camera usage role" )
        CameraRole _role{ CameraRole::Game };
        PROPERTY( Category = "Output", DisplayName = "Render Output", Tooltip = "Render texture / screen rectangle, update rate and feature switches" )
        CameraRenderOutput _renderOutput{};
        PROPERTY( Category = "Post Process", DisplayName = "Post Process", Tooltip = "Per-camera exposure, bloom, vignette, saturation, contrast and letterbox" )
        PostProcessValues _postProcess{};
        PROPERTY( Category = "Lens", DisplayName = "Depth Of Field", Tooltip = "Focus distance and aperture read by depth of field" )
        CameraDepthOfFieldValues _depthOfField{};
        PROPERTY( Category = "Lens", DisplayName = "Lens Shift", Tooltip = "Projection centre shift as a fraction of the screen; +x moves the view right, +y up" )
        float2              _lensShift{ 0.0f, 0.0f };
        SW_TRANSIENT float4 _occlusionHole; ///< 카메라 가림 구멍(저장하지 않는다, `setOcclusionHole`)
        PROPERTY( Category = "Projection", DisplayName = "Orthographic", Tooltip = "Toggle orthographic projection" )
        uint8               _bOrthographic : 1;
        SW_TRANSIENT uint64 _cutFrame;                                       ///< 마지막 `markCut` 의 씬 프레임 번호입니다(저장하지 않는다)
        SW_TRANSIENT uint32 _cutSequence;                                    ///< `markCut` 을 부를 때마다 오르는 차례입니다(0 은 컷 없음)
        SW_TRANSIENT EnumArray<CameraCutReader, uint32> _arrCutSeenSequence; ///< 읽는 쪽마다 마지막으로 본 차례입니다
        Subscription                                    _cameraRegistration; ///< 카메라 레지스트리 등록 구독입니다(`onRegister` 가 받고 `onUnregister` 가 놓는다)
    };
} // namespace sw
