/**
 * @file WidgetComponent.h
 * @brief 오브젝트에 붙는 UI 입니다. 화면 마커(Screen)와 월드 사각형(World) 두 가지가 있으며, 언리얼의 UWidgetComponent, 유니티의 World Space Canvas, Godot 의 SubViewport 를 3D 에 붙이는 방식에 해당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/UI/Screen/UIScreenDef.h"
#include "Engine/UI/WidgetTree/UIPointerState.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimatedValue;
    struct Ray;
    struct EngineDefaultAssets;
    struct UIDocumentAsset;
    struct UILayoutContext;
    struct UIPaintContext;
    struct UIPointerEvent;
    struct WorldWidgetHit;

    class CameraComponent;
    class GameObjectManager;
    class SceneComponent;
    class UICanvasOutput;
    class UIScreen;
    class UIWidgetComponentSubsystem;
    class Widget;
    class WidgetTree;

    /** @brief 위젯 컴포넌트가 그리는 방식입니다. */
    ENUM()
    enum class WidgetSpace : uint8
    {
        Screen, ///< 월드 점을 화면에 투영해 HUD 처럼 보입니다. 크기가 일정하고 가려지지 않습니다.
        World   ///< 렌더 텍스처에 그려 3D 사각형에 붙입니다. 깊이에 가려지고 원근이 있습니다.
    };
} // namespace sw

namespace sw
{
    /** @brief 화면 마커 하나의 이번 프레임 위치입니다(`WidgetComponent::computeMarkerPlacement` 의 결과). */
    struct WidgetMarkerPlacement
    {
        float2  _position{};           ///< 마커의 기준점입니다(피벗이 놓일 위치, UI 단위).
        float32 _scale{ 1.0f };        ///< 거리 배율입니다(`_bScaleWithDistance` 일 때만 1 이 아닙니다).
        float32 _distance{ 0.0f };     ///< 카메라에서 점까지의 거리(m)입니다.
        float32 _edgeAngle{ 0.0f };    ///< 가장자리에 붙였을 때 화면 가운데에서 점 쪽을 향하는 각도입니다(화면 위가 0, 시계 방향, 라디안). 방향 화살표의 렌더 변환 각도로 씁니다.
        uint8   _bVisible{ SW_TRUE };  ///< 보이는지 나타냅니다(카메라 뒤나 화면 밖이고 가장자리에 붙이지 않거나, 최대 거리 밖이면 false).
        uint8   _bClamped{ SW_FALSE }; ///< 화면 밖이라 가장자리에 붙였는지 나타냅니다(방향 화살표 상태).
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 마커 위젯 찾기의 지난 답입니다. 마커마다 프레임마다 트리의 번호 표를 뒤지지 않게 합니다.
     * @details 화면 핸들 · 트리 구조 세대 · 위젯 번호가 모두 지난번과 같을 때만 지난 포인터를 냅니다. 위젯이 떨어지면 세대가 오르고, 다시 연 화면은 핸들이 다릅니다.
     *          핸들은 UI 시스템마다 다시 시작하므로 시스템을 놓을 때는 비웁니다.
     */
    struct SW_API WidgetMarkerCache
    {
        Widget*        _pWidget{ nullptr };
        uint64         _generation{ 0 }; ///< 0 은 트리 구조 세대에 나오지 않는 값이다
        UIScreenHandle _screen{};
        WidgetID       _widget{};

        /** @brief @p screen 의 트리에서 @p widget 을 찾습니다. 없으면 nullptr 입니다. */
        Widget* find( const UIScreen& screen, const WidgetID& widget );
    };

    /**
     * @brief 한 프레임 동안 화면 마커들이 함께 쓰는 게임 카메라입니다(위젯 컴포넌트 서비스가 마커 갱신마다 넘긴다).
     * @details 카메라 찾기와 뷰 · 투영 행렬은 오브젝트 관리자마다 한 번만 구한다(마커 2,000 개가 저마다 구하면 그 몫이 프레임을 먹는다). 관리자가 바뀌면 다시 구한다.
     */
    struct WidgetMarkerView
    {
        const GameObjectManager* _pManager{ nullptr }; ///< 아래 값을 구한 관리자입니다(nullptr 이면 아직 구하지 않았다).
        const CameraComponent*   _pCamera{ nullptr };  ///< 그 관리자의 게임 카메라입니다(없으면 nullptr — 마커를 숨긴다).
        float4x4                 _viewProjection{};
        float3                   _cameraPosition{};
        /**
         * @brief GPU 투영(`CanvasMarkerRecord`)으로 올린 마커들이 함께 쓰는 카메라입니다. 프레임의 첫 GPU 마커의 관리자가 정하고, 다른 관리자의 마커는 CPU 투영으로 남는다
         *        (패킷의 마커 공용 값이 하나라서다).
         */
        const GameObjectManager* _pGPUManager{ nullptr };
        float4x4                 _gpuViewProjection{};
        float3                   _gpuCameraPosition{};
        const UIScreen*          _pMarkerScreen{ nullptr }; ///< 서비스의 마커 화면입니다(갱신마다 한 번 찾는다. 닫기는 지연이라 갱신 동안 산다)
    };
} // namespace sw

namespace sw
{
    /**
     * @class WidgetComponent
     * @brief 오브젝트 위치에 위젯 하나를 띄웁니다.
     * @details Screen: 위젯 컴포넌트 서비스(`UIWidgetComponentSubsystem`)의 HUD 레이어 마커 화면(캔버스 패널)에 위젯을 자식으로 두고, 매 프레임 UI 갱신의 레이아웃 앞 칸
     *          (게임 틱과 트랜스폼 적용 뒤, 병렬 틱 밖)이 오브젝트의 월드 점을 게임 카메라로 투영해 그 위젯의 화면 앵커(`UIScreenMarkers::setAnchor`)를 옮긴다.
     *          위젯은 피벗이 앵커 점에 오도록 원점 기준으로 배치 · 칠하고, 위치와 거리 배율은 캔버스 셰이더가 앵커로 적용한다. 그래서 마커가 움직여도
     *          다시 배치 · 칠하지 않고 사각형 버퍼도 다시 올리지 않는다(RTS 이름 2,000 개 기준). 마커 내용은 자르기를 쓸 수 없다.
     *          World: 위젯 트리를 렌더 텍스처에 그려 사각형 메시에 붙인다(렌더 텍스처 경로는 `getRenderTargetPath`).
     *
     *          위젯은 시작할 때 문서(`_documentPath`, 없으면 파생 클래스의 `getDefaultDocument`)로 만들거나 `setContent` 로 코드가 넘긴다(넘긴 것이 있으면 문서를 읽지 않는다). 화면 마커는 `_drawSize` 가 있으면 그 크기로 고정해 레이아웃 경계가 되고,
     *          없으면 위젯의 원하는 크기를 쓴다. 기준점은 주 씬 컴포넌트의 위치 + `_worldOffset`(월드 축, 머리 위 HP 바)이다(씬 컴포넌트가 없으면 시작할 때 오류를 남긴다).
     *          카메라 뒤나 화면 밖은 숨기고(`_bClampToScreenEdge` 면 가장자리에 붙인다), `_maxDistance` 밖도 숨긴다. 코드가 `setHidden` 으로 숨길 수도 있다
     *          (HP 바의 "맞으면 보임" 정책이며 저장하지 않는다). 2D(직교 카메라)도 같은 코드로 처리한다. 서버처럼 UI 가 없으면 아무것도 하지 않는다.
     */
    REFLECT( Category = "UI", DisplayName = "Widget Component", Tooltip = "Shows a widget attached to this object, as a screen marker or a world quad", Meta = "Icon=Widget" )
    class SW_API WidgetComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 풀 반환: 마커는 스스로 바꾸는 실행 상태가 없습니다 — 내용을 채우는 쪽(HP 바)이 자기 되돌리기에서 되돌립니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override { return SpawnStateReset::Reset; }

        explicit WidgetComponent( GameObject& owner );
        ~WidgetComponent() override;

        /** @brief UI 시스템에 등록합니다(화면 마커면 마커 화면에 위젯을 붙입니다). */
        void onBeginPlay() override;
        /** @brief 등록을 해제합니다(화면 마커 위젯을 뗍니다). */
        void onEndPlay() override;
        /** @brief 플레이 중 인스펙터에서 바꾼 `World Size` 를 사각형 메시에도 건다(광선 판정과 보이는 사각형이 같아야 한다). */
        void onPropertyChanged( hashed_string propertyName ) override;

        /** @brief 띄울 위젯을 넘깁니다. 시작 뒤면 곧바로 마커로 붙고, 시작 전이면 시작할 때 붙습니다(기존 위젯은 지웁니다). */
        void setContent( unique_ptr<Widget> content );
        /** @brief 지금 띄우는 위젯입니다(없으면 nullptr). 포인터는 그 호출 안에서만 씁니다. */
        Widget* getContent() const;
        /** @brief `content.<프로퍼티>` 는 콘텐츠 루트 위젯, `content/<이름>.<프로퍼티>` 는 그 아래 이름의 위젯(World 공간 — 화면 마커는 이름을 지운다)의 실수 프로퍼티입니다. 그 밖은 리플렉션 경로입니다. */
        [[nodiscard]] bool readAnimatedValue( string_view path, AnimatedValue& outValue ) const override;
        bool               writeAnimatedValue( string_view path, const AnimatedValue& value ) override;

        WidgetSpace   getSpace() const { return _space; }
        void          setSpace( WidgetSpace space ) { _space = space; }
        const float2& getDrawSize() const { return _drawSize; }
        void          setDrawSize( const float2& drawSize )
        {
            _drawSize      = drawSize;
            _bGPUSlotDirty = SW_TRUE;
        }
        const float2& getPivot() const { return _pivot; }
        const float2& getWorldSize() const { return _worldSize; }
        void          setWorldSize( const float2& worldSize );
        void          setPivot( const float2& pivot )
        {
            _pivot         = pivot;
            _bGPUSlotDirty = SW_TRUE;
        }
        void          setScreenOffset( const float2& offset ) { _screenOffset = offset; }
        const float3& getWorldOffset() const { return _worldOffset; }
        void          setWorldOffset( const float3& offset ) { _worldOffset = offset; }
        /** @brief 화면 마커를 숨깁니다(코드의 보이기 정책이며 저장하지 않습니다). 다음 `updateScreenMarker` 가 접습니다. */
        void setHidden( bool bHidden ) { _bHidden = bHidden ? SW_TRUE : SW_FALSE; }
        /**
         * @brief 이 마커의 화면 투영을 렌더러의 컴퓨트가 하는지 나타냅니다(`gv_uiMarkerGpuProjection` 가 켜져 있고 CPU 가 위치를 알아야 하는 기능이 없을 때).
         * @details CPU 가 위치를 알아야 하는 것: 물리 가림(`_bOccludedByPhysics`), 놓인 자리를 읽는 파생 클래스(`needsMarkerPlacement`), 그리기 크기가 없는(원하는 크기로 피벗을 맞추는) 마커.
         *          언리얼 위젯 컴포넌트의 일괄 월드 UI · 유니티 UI Toolkit 월드 스페이스처럼 위치는 GPU 가 투영하고 위젯은 한 번 배치한다.
         */
        bool isGPUProjected() const;
        void setClampToScreenEdge( bool bClamp ) { _bClampToScreenEdge = bClamp; }
        void setMaxDistance( float32 maxDistance ) { _maxDistance = maxDistance; }
        void setScaleWithDistance( bool bScale, float32 referenceDistance );

        /** @brief World 일 때 위젯을 그리는 렌더 텍스처 경로입니다(`rendertarget/widget_<컴포넌트 id>`). */
        string getRenderTargetPath() const;

        /**
         * @brief 화면 마커의 위치를 계산합니다(순수 함수이며 테스트가 직접 부릅니다).
         * @param viewProjection 게임 카메라의 뷰와 투영 행렬입니다(행 벡터, `float4::transform`).
         * @param cameraPosition 카메라 월드 위치입니다(거리와 배율 계산용).
         * @param worldPosition  마커를 띄울 월드 점입니다.
         * @param viewportSize   UI 뷰포트 크기입니다(UI 단위).
         */
        WidgetMarkerPlacement computeMarkerPlacement( const float4x4& viewProjection, const float3& cameraPosition, const float3& worldPosition,
                                                      const float2& viewportSize ) const;
        /**
         * @brief 이번 프레임의 마커 위치를 적용합니다(위젯 컴포넌트 서비스가 UI 갱신의 레이아웃 앞에서 부르며, 오브젝트 위치는 스스로 찾습니다).
         * @param inoutView 이번 프레임의 마커들이 함께 쓰는 카메라입니다. 자기 관리자의 것이 아니면 다시 구해 채웁니다.
         */
        void updateScreenMarker( const UIViewport& viewport, WidgetMarkerView& inoutView );
        /**
         * @brief 이번 프레임 GPU 투영 마커의 공용 값을 만듭니다(위젯 컴포넌트 서비스가 마커 갱신 뒤 한 번 부른다). 투영 · 거리 배율의 상수는 CPU 투영(`computeMarkerPlacement`)과 같은 값이다.
         * @param view 마커 갱신이 채운 카메라입니다(`_pGPUManager` 가 nullptr 이면 GPU 마커가 없어 `outView` 는 비어 있다).
         * @param viewportSize UI 뷰포트 크기(UI 단위)입니다. 배율(`_uiScale`)은 `UIScreenMarkers::publishCanvasAnchors` 가 채운다.
         */
        static void makeGPUMarkerView( const WidgetMarkerView& view, const float2& viewportSize, CanvasMarkerView& outView );
        /** @brief 계산한 위치를 마커 위젯의 화면 앵커에 적습니다(테스트가 카메라 없이 부릅니다). 보이면 끝에 `onMarkerPlaced` 를 부릅니다. */
        void applyPlacement( const WidgetMarkerPlacement& placement );
        /**
         * @brief 등록할 위젯 컴포넌트 서비스를 바꿉니다. 기존 서비스에서 마커를 떼고 등록을 해제한 뒤, 새 서비스에 등록하고 마커를 붙입니다. nullptr 이면 해제만 합니다.
         * @details 시작할 때 씬이 받은 엔진 범위의 서비스로 부르고(서버처럼 없으면 아무것도 하지 않는다), 끝날 때 nullptr 로 부른다. 테스트는 자기 서비스를 넘긴다.
         */
        void linkUIService( UIWidgetComponentSubsystem* pService );
        /** @brief 서비스가 먼저 종료된 경우 등록과 마커를 알림 없이 잊습니다(`UIWidgetComponentSubsystem::shutdownSubsystem` 이 부릅니다). */
        void removeUIService();

        // --- World(렌더 텍스처 사각형) -----------------------------------------------
        /** @brief World 의 렌더 텍스처 크기입니다(픽셀 = UI 단위, 배율 1). `_drawSize` 를 쓰며, 없으면 기본 256 × 128 입니다. */
        float2 getWorldTextureSize() const;
        /**
         * @brief World 위젯 트리를 배치하고 칠해 렌더 텍스처 목록을 갱신합니다(위젯 컴포넌트 서비스가 UI 갱신의 레이아웃 뒤에서 부르며, 배율 1, 뷰포트는 텍스처 크기).
         * @details 내용이 지난번과 같으면 번호를 올리지 않으므로 렌더러가 텍스처를 다시 그리지 않는다. 트리에 다시 잴 위젯도 무효화도 없으면(`UIPaintContext::canReuseOutput`)
         *          칠하기 · 목록 견주기 자체를 건너뛴다 — 카메라에 안 보이는 위젯도 멈춰 있으면 비용이 없다. 안 보이는 위젯을 절두체로 거르지는 않는다: 보는 뷰(게임 카메라 · 에디터 씬 뷰 ·
         *          다른 렌더 텍스처 카메라)를 게임 스레드가 다 알지 못해, 거르면 다른 뷰에서 비어 보이는 텍스처가 생긴다.
         */
        void updateWorldCanvas( const UILayoutContext& baseLayout, const UIPaintContext& basePaint );
        /** @brief World 목록을 렌더 텍스처 대상으로 덧붙입니다(`UIWidgetComponentSubsystem::appendWorldCanvases`). World 가 아니거나 트리가 없으면 아무것도 하지 않습니다. */
        void appendWorldCanvas( vector<CanvasTargetDrawList>& inoutListTarget ) const;
        /** @brief World 사각형 오브젝트입니다(없으면 무효이며, 시작할 때 오브젝트 아래에 만듭니다). */
        GameObjectHandle getWorldQuad() const { return _worldQuad; }

        // --- World 입력(광선으로 사건 보내기) ------------------------------------------
        /** @brief 광선으로 이 위젯에 포인터를 보낼 수 있는지 나타냅니다(World 이고 입력을 켰고 트리가 있을 때). */
        bool canAcceptWorldInput() const { return _space == WidgetSpace::World && _bAcceptsInput && _worldTree != nullptr; }
        void setAcceptsInput( bool bAccepts ) { _bAcceptsInput = bAccepts; }
        /** @brief 물리 바디가 광선(World 입력) · 카메라와 마커 점 사이(Screen 마커)를 막으면 입력을 받지 않거나 마커를 숨깁니다. */
        void setOccludedByPhysics( bool bOccluded ) { _bOccludedByPhysics = bOccluded; }
        bool isOccludedByPhysics() const { return _bOccludedByPhysics; }
        /**
         * @brief 광선이 이 위젯의 사각형을 맞히는 자리를 위젯 좌표로 구합니다. 사각형은 오브젝트의 주 씬 컴포넌트 월드 행렬에 `_worldSize` 를 곱한 것입니다(`createWorldQuad` 와 같다).
         * @param bRequireInside false 면 사각형 밖의 평면 점도 돌려줍니다(포인터를 잡은 위젯의 끌기).
         * @return 입력을 받지 않거나, 맞히지 않았거나, 물리 씬이 광선을 사각형보다 가까이에서 막으면(`_bOccludedByPhysics`) false 입니다.
         */
        [[nodiscard]] bool pickWorld( const Ray& ray, bool bRequireInside, WorldWidgetHit& outHit ) const;
        /** @brief 포인터 이벤트 하나(위젯 좌표)를 이 위젯의 트리로 보냅니다. 이 위젯만 쓰는 호버 · 잡기 상태가 있어 Enter · Leave 가 맞는다. */
        UIPointerResult dispatchWorldPointer( const UIPointerEvent& event );
        /** @brief 이 위젯의 호버를 모두 풉니다(포인터가 떠났다). 잡은 위젯이 있으면 유지합니다. */
        void clearWorldHover();
        /** @brief 이 위젯 안의 위젯이 포인터를 잡고 있으면 true 입니다(끌기 중에는 광선이 벗어나도 이벤트를 이 위젯이 받는다). */
        bool isWorldPointerCaptured() const { return _worldPointer.getCaptureTree() != nullptr; }

    protected:
        /** @brief 문서 칸(`_documentPath`)을 적지 않았을 때 쓸 엔진 문서입니다. 비면 문서 없이 시작합니다(내용은 코드가 넘긴다). */
        virtual string_view getDefaultDocument( const EngineDefaultAssets& documents ) const;
        /**
         * @brief 문서로 만든 내용이 붙기 전에 부릅니다. 파생 클래스가 자기 칸을 이름으로 찾은 위젯에 옮기고 위젯 번호를 기억합니다.
         * @details 화면 마커들은 한 트리를 나눠 쓰므로 이름은 이 호출 뒤에 지워진다(World 는 남는다) — 뒤에는 번호로 찾는다.
         * @return 문서가 필요한 위젯을 갖추지 못했으면 이유를 로그에 남기고 false 입니다(내용을 붙이지 않는다).
         */
        [[nodiscard]] virtual bool onDocumentCreated( Widget& content );
        /** @brief 화면 마커를 이번 프레임 위치에 놓았을 때 부릅니다(보일 때만). 파생 클래스(목표 마커)가 방향 화살표와 거리 텍스트를 쓰는 곳입니다. 기본은 아무것도 하지 않습니다. */
        virtual void onMarkerPlaced( Widget& marker, const WidgetMarkerPlacement& placement );
        /**
         * @brief `onMarkerPlaced` 를 재정의해 놓인 자리(화면 좌표 · 가장자리 각도)를 읽는 파생 클래스는 true 를 돌려줍니다. 그러면 투영을 CPU 가 합니다(GPU 투영은 결과를 게임 스레드로 돌려주지 않는다).
         */
        virtual bool needsMarkerPlacement() const;
        /**
         * @brief 이번 프레임에 화면 마커를 보일지 파생 클래스가 정합니다(목표 마커는 퀘스트 목표가 열렸을 때만). 기본은 true 입니다.
         * @details `updateScreenMarker`(UI 갱신, 병렬 틱 밖)가 부르므로 다른 오브젝트의 게임 상태를 읽어도 된다. `setHidden` 은 코드가 거는 숨김이고 이것은 데이터가 정하는 보임이다.
         */
        virtual bool shouldShowMarker();

    private:
        /** @brief 마커 화면 @p pScreen 의 내 위젯에 위치를 적습니다(`applyPlacement`). */
        void applyPlacementOn( const UIScreen* pScreen, const WidgetMarkerPlacement& placement );
        /** @brief 문서로 내용을 만들어 넘깁니다. 문서가 없으면 아무것도 하지 않습니다. */
        void createDocumentContent( UIWidgetComponentSubsystem& service );
        /** @brief 콘텐츠를 UI 시스템의 마커 화면에 붙입니다(등록과 콘텐츠가 모두 있을 때). */
        void attachMarker();
        /** @brief 마커 위젯을 떼어 지웁니다. */
        void detachMarker();
        /** @brief GPU 투영 마커의 한 프레임분입니다 — 보이기 규칙은 CPU 가 정하고(상태가 바뀔 때만 위젯을 만진다), 월드 점만 앵커 기록에 싣는다. */
        void updateGPUMarker( const SceneComponent* pScene, bool bMarkerHidden );
        /** @brief GPU 투영 마커가 CPU 로 돌아가거나 떼질 때 앵커 기록을 내리고 상태를 되돌립니다. */
        void releaseGPUMarker();
        /** @brief 마커 위젯의 슬롯(고정 크기 · 피벗)을 정합니다 — `applyPlacement` 와 GPU 투영이 같은 규칙을 쓴다. */
        void applyMarkerSlot( Widget& marker );
        /** @brief World 사각형(자식 오브젝트: 스프라이트 사각형 메시와, 렌더 텍스처를 읽는 프리멀티플라이 스프라이트 머티리얼 인스턴스)을 만듭니다. */
        void createWorldQuad();
        /** @brief World 사각형 오브젝트를 지웁니다. */
        void destroyWorldQuad();
        /** @brief 사각형 메시의 로컬 배율입니다. 그리기(`createWorldQuad`) · 광선 판정(`computeWorldQuadMatrix`) · 크기 변경이 모두 이 값을 쓴다. */
        float3 getWorldQuadScale() const { return float3{ _worldSize._x, _worldSize._y, 1.0f }; }
        /** @brief 만든 사각형 메시에 지금 `_worldSize` 를 다시 겁니다(없으면 아무것도 하지 않는다). */
        void applyWorldQuadScale();
        /** @brief 사각형(단위 → 월드) 행렬입니다. 주 씬 컴포넌트가 없으면 false 입니다. */
        bool computeWorldQuadMatrix( float4x4& outMatrix ) const;
        /** @brief @p origin 에서 @p direction(길이 1)으로 @p distance 보다 가까이에서 물리 바디가 광선을 막으면 true 입니다(이 오브젝트 자신은 보지 않는다). 물리 씬이 없으면 false 입니다. */
        bool isRayBlockedByPhysics( const float3& origin, const float3& direction, float32 distance ) const;

    private:
        PROPERTY( Transient )
        unique_ptr<Widget> _pendingContent; ///< 아직 마커 화면에 붙이지 않은 위젯입니다.
        WidgetID           _markerWidget;   ///< 마커 화면에 붙인 위젯입니다(없으면 무효).
        PROPERTY( Transient )
        WidgetMarkerCache _markerCache; ///< `_markerWidget` 찾기의 지난 답입니다.
        PROPERTY( Transient )
        UIPointerState              _worldPointer; ///< World 위젯 트리의 호버와 포인터 잡기 상태입니다(광선 입력).
        UIWidgetComponentSubsystem* _pUIService;   ///< 등록한 위젯 컴포넌트 서비스입니다(없으면 nullptr).
        PROPERTY( Transient )
        unique_ptr<WidgetTree> _worldTree; ///< World 위젯 트리입니다(루트는 콘텐츠).
        PROPERTY( Transient )
        unique_ptr<UICanvasOutput> _pWorldOutput; ///< World 의 그리기 목록 · 내용 번호입니다(텍스처 픽셀). 첫 World 트리를 세울 때 만든다.
        PROPERTY( Transient )
        hashed_string _worldTargetName; ///< 렌더 텍스처 경로(`getRenderTargetPath`)의 이름입니다. `_pWorldOutput` 을 만들 때 정한다.
        PROPERTY( Transient )
        GameObjectHandle _worldQuad; ///< World 의 사각형 자식 오브젝트입니다.
        PROPERTY( Transient )
        uint32 _gpuAnchor; ///< GPU 투영 마커의 앵커 번호입니다(`_gpuState` 가 `Off` 가 아닐 때 뜻이 있다).
        PROPERTY( Transient )
        uint8 _bHidden; ///< 코드가 숨겼는지 나타냅니다(`setHidden`, 저장하지 않습니다).
        PROPERTY( Transient )
        uint8 _gpuState; ///< GPU 투영의 위젯 쪽 상태입니다(0 꺼짐 · 1 접힘 · 2 보임). 상태가 바뀔 때만 위젯을 만진다.
        PROPERTY( Transient )
        uint8 _bGPUSlotDirty; ///< GPU 투영 마커의 슬롯을 다시 정해야 합니다(그리기 크기 · 피벗이 바뀌었거나 처음).
        PROPERTY( DisplayName = "Document", Tooltip = "UI document to show; empty = the component's own default (or content set by code)" )
        AssetRef<UIDocumentAsset> _documentPath;
        PROPERTY( DisplayName = "Space" )
        WidgetSpace _space{ WidgetSpace::Screen };
        PROPERTY( DisplayName = "Draw Size", Tooltip = "Screen: fixed marker size (0 = desired size). World: render texture size", Meta = "Units=ui" )
        float2 _drawSize{};
        PROPERTY( DisplayName = "Pivot", Tooltip = "Point of the widget placed on the anchor (0..1)" )
        float2 _pivot{ 0.5f, 1.0f };
        PROPERTY( DisplayName = "World Size", Tooltip = "World quad size (World space)", Units = m )
        float2 _worldSize{ 1.0f, 0.5f };
        PROPERTY( DisplayName = "Screen Offset", Meta = "Units=ui" )
        float2 _screenOffset{};
        PROPERTY( DisplayName = "World Offset", Tooltip = "Screen: offset of the anchor from the object position, on the world axes", Units = m )
        float3 _worldOffset{};
        PROPERTY( DisplayName = "Max Distance", Tooltip = "Hide beyond this distance from the camera; 0 = no limit", Min = 0.0, Units = m )
        float32 _maxDistance{ 0.0f };
        PROPERTY( DisplayName = "Reference Distance", Tooltip = "Distance at which a distance-scaled marker has scale 1", Min = 0.01, Units = m )
        float32 _referenceDistance{ 10.0f };
        PROPERTY( DisplayName = "Clamp To Screen Edge", Tooltip = "Keep off-screen markers on the screen edge instead of hiding them" )
        uint8 _bClampToScreenEdge : 1;
        PROPERTY( DisplayName = "Scale With Distance" )
        uint8 _bScaleWithDistance : 1;
        PROPERTY( DisplayName = "Accepts Input", Tooltip = "World: pointer rays (mouse, or code through UIWidgetComponentSubsystem::routeWorldPointer) reach the widgets; they are not drawn differently" )
        uint8 _bAcceptsInput : 1;
        PROPERTY( DisplayName = "Occluded By Physics", Tooltip = "World input: a physics body in front of the quad blocks the ray. Screen: hide the marker while a body is between the camera and the marker point" )
        uint8 _bOccludedByPhysics : 1;
    };
} // namespace sw
