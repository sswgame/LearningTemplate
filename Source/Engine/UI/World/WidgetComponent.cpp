#include "pch.h"

#include "Engine/UI/World/WidgetComponent.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Visual/2D/SpriteRenderUtil.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/UI/Animation/UIAnimatedProperty.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UICanvasPaintState.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/World/UIWidgetComponentSubsystem.h"
#include "Engine/UI/World/WorldWidgetHit.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    /// true 면 화면 마커의 월드 → 화면 투영을 렌더러의 컴퓨트(`canvas_marker.hlsl`)가 합니다(`WidgetComponent::isGPUProjected` 조건을 만족하는 마커만).
    /// 켜려면 엔진 셰이더를 쿠킹해야 하고 컴퓨트 능력이 있는 백엔드여야 한다(없으면 렌더러가 오류를 남기고 마커를 그리지 않는다 — CPU 투영으로 대신하지 않는다).
    SW_GLOBAL_VARIABLE( bool, gv_uiMarkerGpuProjection, false, "화면 마커(이름표 · HP 바)의 화면 투영을 GPU 컴퓨트로 한다 — 마커 2,000 개 이상에서 GT.UI.Markers 를 줄인다(컴퓨트 백엔드 + 쿠킹된 canvas_marker 셰이더 필요)" );
} // namespace sw

namespace sw
{
    namespace
    {
        struct WidgetComponentInternal
        {
            /** @brief 가장자리에 붙인 마커가 화면 변에서 띄우는 거리(UI 단위)입니다. */
            static constexpr float32 kEdgeMargin = 24.0f;
            /** @brief 거리 배율의 범위입니다(멀어도 읽을 수 있고, 가까워도 화면을 덮지 않게 합니다). */
            static constexpr float32 kMinDistanceScale = 0.25f;
            static constexpr float32 kMaxDistanceScale = 2.0f;
            /** @brief 원근 나누기의 w 가 이보다 작으면 카메라 뒤(또는 눈 위치)로 봅니다. */
            static constexpr float32 kMinClipW = 1e-5f;
            /** @brief 그리기 크기를 정하지 않은 World 위젯의 렌더 텍스처 크기입니다. */
            static constexpr float32 kDefaultWorldWidth  = 256.0f;
            static constexpr float32 kDefaultWorldHeight = 128.0f;
            /** @brief 물리 바디가 사각형 · 마커 점에서 이만큼(m) 안쪽에서 닿으면 그 점 자신의 표면으로 보고 막지 않은 것으로 칩니다. */
            static constexpr float32 kOcclusionTolerance = 0.05f;

            /** @brief @p widget 과 그 아래의 이름을 지웁니다 — 화면 마커들이 한 트리를 나눠 써 같은 문서의 이름이 겹친다. */
            static void clearNames( Widget& widget )
            {
                widget.setName( hashed_string{} );
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    clearNames( *child );
                }
            }

            static constexpr string_view kContentPrefix = "content";

            /** @brief @p widget 과 그 아래에서 이름이 @p name 인 위젯입니다. */
            static Widget* findByName( Widget& widget, const hashed_string& name )
            {
                if ( widget.getName() == name )
                    return &widget;
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    if ( Widget* pFound = findByName( *child, name ) )
                        return pFound;
                }
                return nullptr;
            }

            /** @brief `content[/<이름>].<프로퍼티>` 의 위젯과 실수 프로퍼티를 찾습니다. 섞을 수 없는(글 · 정수) 프로퍼티면 nullptr 입니다. */
            static Widget* findContentProperty( Widget* pContent, const string_view path, UIAnimatedProperty& outProperty )
            {
                const size_t dot = path.find( '.' );
                if ( pContent == nullptr || dot == string_view::npos )
                    return nullptr;
                const string_view target  = path.substr( 0, dot ).substr( kContentPrefix.size() );
                Widget*           pWidget = pContent;
                if ( target.empty() == false )
                    pWidget = target.front() == '/' ? findByName( *pContent, hashed_string( target.substr( 1 ) ) ) : nullptr;
                if ( pWidget == nullptr || pWidget->getTypeInfo() == nullptr )
                    return nullptr;
                const expected<void> resolved = UIAnimatedProperty::resolve( *pWidget->getTypeInfo(), path.substr( dot + 1 ), outProperty );
                return resolved.has_value() && outProperty._componentCount > 0 ? pWidget : nullptr;
            }

            /**
             * @brief @p widget 의 씬이 받은 엔진 범위(`SceneEngineSubsystems::_pEngineSubsystems`)에서 찾은 위젯 컴포넌트 서비스입니다. 서버처럼 없거나 시작 전이면 nullptr 입니다.
             * @details 전역 표(`engine::findSubsystem`)를 다시 찾지 않는다 — 씬 쪽은 만들 때 받은 묶음만 본다(`SceneEngineSubsystems.h` 머리말).
             */
            static UIWidgetComponentSubsystem* findUIService( const WidgetComponent& widget )
            {
                const GameObjectManager* pManager = widget.findManager();
                if ( pManager == nullptr )
                    return nullptr;
                UIWidgetComponentSubsystem* pService = findSubsystemFrom<UIWidgetComponentSubsystem>( pManager->getSceneEngineSubsystems()._pEngineSubsystems );
                return pService != nullptr && pService->isActive() ? pService : nullptr;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    Widget* WidgetMarkerCache::find( const UIScreen& screen, const WidgetID& widget )
    {
        const uint64 generation = screen.getTree().getStructureGeneration();
        const bool   bSame      = _generation == generation && _screen == screen.getHandle() && _widget == widget;
        if ( bSame == false )
        {
            _pWidget    = screen.getTree().findWidgetByID( widget );
            _generation = generation;
            _screen     = screen.getHandle();
            _widget     = widget;
        }
        return _pWidget;
    }

    WidgetComponent::WidgetComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _pendingContent{}
        , _markerWidget{ kInvalidWidgetID }
        , _markerCache{}
        , _worldPointer{}
        , _pUIService{ nullptr }
        , _worldTree{}
        , _pWorldOutput{}
        , _worldTargetName{}
        , _worldQuad{}
        , _gpuAnchor{ 0 }
        , _bHidden{ SW_FALSE }
        , _gpuState{ 0 }
        , _bGPUSlotDirty{ SW_TRUE }
        , _bClampToScreenEdge{ SW_FALSE }
        , _bScaleWithDistance{ SW_FALSE }
        , _bAcceptsInput{ SW_FALSE }
        , _bOccludedByPhysics{ SW_FALSE }
    {
    }

    WidgetComponent::~WidgetComponent()
    {
        linkUIService( nullptr );
    }

    void WidgetComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        // 마커와 월드 사각형은 주 씬 컴포넌트의 월드 점을 따른다 — 위젯 자신이 씬 컴포넌트라(언리얼 `UWidgetComponent`) 오브젝트에 늘 주 씬 컴포넌트가 있다.
        UIWidgetComponentSubsystem* pService = WidgetComponentInternal::findUIService( *this );
        if ( pService != nullptr && getContent() == nullptr )
            createDocumentContent( *pService );
        linkUIService( pService );
        if ( pService != nullptr && _space == WidgetSpace::World )
            createWorldQuad();
    }

    void WidgetComponent::createDocumentContent( UIWidgetComponentSubsystem& service )
    {
        const string_view path = _documentPath.empty() ? getDefaultDocument( service.getEngineDefaultAssets() ) : string_view{ _documentPath.path() };
        if ( path.empty() )
            return;
        unique_ptr<Widget> content = service.instantiateDocument( path );
        if ( content == nullptr || onDocumentCreated( *content ) == false )
            return; // 이유는 만든 쪽이 남겼다
        if ( _space == WidgetSpace::Screen )
            WidgetComponentInternal::clearNames( *content );
        setContent( std::move( content ) );
    }

    string_view WidgetComponent::getDefaultDocument( const EngineDefaultAssets& /*documents*/ ) const
    {
        return {};
    }

    bool WidgetComponent::onDocumentCreated( Widget& /*content*/ )
    {
        return true;
    }

    void WidgetComponent::onEndPlay()
    {
        destroyWorldQuad();
        linkUIService( nullptr );
        SceneComponent::onEndPlay();
    }

    void WidgetComponent::linkUIService( UIWidgetComponentSubsystem* pService )
    {
        if ( _pUIService == pService )
            return;
        if ( _pUIService != nullptr )
        {
            detachMarker();
            _pUIService->unregisterComponent( *this );
        }
        _pUIService = pService;
        if ( _pUIService == nullptr )
            return;
        _pUIService->registerComponent( *this );
        attachMarker();
    }

    void WidgetComponent::removeUIService()
    {
        _pUIService    = nullptr;
        _markerWidget  = kInvalidWidgetID;
        _markerCache   = WidgetMarkerCache{}; // 새 UI 시스템은 화면 핸들 · 위젯 번호를 처음부터 낸다
        _gpuState      = 0;                   // 앵커 표는 서비스와 함께 사라졌다
        _bGPUSlotDirty = SW_TRUE;
    }

    void WidgetComponent::setContent( unique_ptr<Widget> content )
    {
        detachMarker();
        _pendingContent = std::move( content );
        attachMarker();
    }

    Widget* WidgetComponent::getContent() const
    {
        if ( _pendingContent != nullptr )
            return _pendingContent.get();
        if ( _worldTree != nullptr )
            return _worldTree->getRoot();
        return _pUIService != nullptr ? _pUIService->findScreenMarker( _markerWidget ) : nullptr;
    }

    bool WidgetComponent::readAnimatedValue( const string_view path, AnimatedValue& outValue ) const
    {
        if ( StringUtil::startsWith( path, WidgetComponentInternal::kContentPrefix ) == false )
            return SceneComponent::readAnimatedValue( path, outValue );
        UIAnimatedProperty property;
        const Widget*      pWidget = WidgetComponentInternal::findContentProperty( getContent(), path, property );
        if ( pWidget == nullptr )
            return false;
        const UIAnimatedValue value = property.readValue( *pWidget );
        outValue                    = AnimatedValue{};
        for ( uint32 index = 0; index < property._componentCount; ++index )
        {
            outValue._arrChannel[index] = static_cast<float64>( value._arrComponent[index] );
        }
        outValue._channelCount = property._componentCount;
        return true;
    }

    bool WidgetComponent::writeAnimatedValue( const string_view path, const AnimatedValue& value )
    {
        if ( StringUtil::startsWith( path, WidgetComponentInternal::kContentPrefix ) == false )
            return SceneComponent::writeAnimatedValue( path, value );
        UIAnimatedProperty property;
        Widget*            pWidget = WidgetComponentInternal::findContentProperty( getContent(), path, property );
        if ( pWidget == nullptr )
            return false;
        UIAnimatedValue widgetValue = property.readValue( *pWidget );
        for ( uint32 index = 0; index < property._componentCount && index < value._channelCount; ++index )
        {
            widgetValue._arrComponent[index] = static_cast<float32>( value._arrChannel[index] );
        }
        return property.writeValue( *pWidget, widgetValue );
    }

    void WidgetComponent::setScaleWithDistance( bool bScale, float32 referenceDistance )
    {
        _bScaleWithDistance = bScale;
        _referenceDistance  = MathUtil::max( 0.01f, referenceDistance );
    }

    string WidgetComponent::getRenderTargetPath() const
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "rendertarget/widget_%#", getComponentID() );
        return resultBuilder.toString();
    }

    void WidgetComponent::attachMarker()
    {
        UIWidgetComponentSubsystem* const pService = _pUIService;
        if ( pService == nullptr || _pendingContent == nullptr )
            return;
        if ( _space == WidgetSpace::World )
        {
            // World: 자기 트리(화면 스택 밖이라 포커스가 없고, 포인터는 위젯 컴포넌트 서비스가 광선으로 보낸다)에 배치하고 렌더 텍스처로 칠한다.
            if ( _worldTree == nullptr )
                _worldTree = make_unique<WidgetTree>();
            if ( _pWorldOutput == nullptr )
            {
                _pWorldOutput    = make_unique<UICanvasOutput>();
                _worldTargetName = hashed_string( getRenderTargetPath() ); // 프레임마다 모으는 `appendWorldCanvas` 가 경로 글을 다시 만들지 않게
            }
            // 트리를 내렸다 다시 세워도 이어 간다 — 내용 번호가 되돌아가면 렌더러가 옛 텍스처를 새 내용으로 본다
            _worldTree->setRoot( std::move( _pendingContent ) );
            return;
        }
        if ( _markerWidget != kInvalidWidgetID )
            return;
        // 첫 위치가 정해지기 전에는 접어 둔다(왼쪽 위에 한 프레임 보이지 않게 하기 위해서다).
        _pendingContent->setVisibility( WidgetVisibility::Collapsed );
        _markerWidget = pService->addScreenMarker( std::move( _pendingContent ) );
    }

    void WidgetComponent::detachMarker()
    {
        _worldTree.reset();
        if ( _markerWidget == kInvalidWidgetID )
            return;
        releaseGPUMarker(); // 앵커를 돌려주기 전에 GPU 기록을 내린다
        if ( _pUIService != nullptr )
            _pUIService->removeScreenMarker( _markerWidget );
        _markerWidget  = kInvalidWidgetID;
        _bGPUSlotDirty = SW_TRUE;
    }

    bool WidgetComponent::needsMarkerPlacement() const
    {
        return false;
    }

    bool WidgetComponent::isGPUProjected() const
    {
        const bool bFixedSize = _drawSize._x > 0.0f && _drawSize._y > 0.0f; // 원하는 크기로 피벗을 맞추는 마커는 CPU 가 크기를 읽어야 한다
        return gv_uiMarkerGpuProjection && _space == WidgetSpace::Screen && bFixedSize && _bOccludedByPhysics == false && needsMarkerPlacement() == false;
    }

    void WidgetComponent::releaseGPUMarker()
    {
        if ( _gpuState == 0 )
            return;
        if ( _pUIService != nullptr )
            _pUIService->getMarkers().clearGPUMarker( _gpuAnchor );
        _gpuState = 0;
    }

    void WidgetComponent::updateGPUMarker( const SceneComponent* pScene, bool bMarkerHidden )
    {
        UIWidgetComponentSubsystem* const pService = _pUIService;
        if ( pService == nullptr )
            return;
        // 위젯은 상태가 바뀔 때만 만진다(접힘 ↔ 보임, 슬롯 변경). 매 프레임 하는 일은 월드 점을 기록에 적는 것뿐이다.
        const uint8 wantedState = bMarkerHidden ? 1 : 2;
        const bool  bSlotDirty  = wantedState == 2 && _bGPUSlotDirty == SW_TRUE;
        if ( _gpuState != wantedState || bSlotDirty )
        {
            Widget* pMarker = pService->findScreenMarker( _markerWidget );
            if ( pMarker == nullptr )
                return;
            _gpuAnchor = pMarker->getPaintAnchor();
            if ( wantedState == 1 )
            {
                pMarker->setVisibility( WidgetVisibility::Collapsed );
                pService->getMarkers().clearGPUMarker( _gpuAnchor );
            }
            else
            {
                applyMarkerSlot( *pMarker );
                pMarker->setVisibility( WidgetVisibility::HitTestInvisible ); // 마커는 클릭을 막지 않는다
            }
            _gpuState = wantedState;
        }
        if ( bMarkerHidden || pScene == nullptr )
            return;
        CanvasMarkerRecord record{};
        record._worldPosition     = pScene->getWorldPosition() + _worldOffset;
        record._maxDistance       = _maxDistance;
        record._screenOffset      = _screenOffset;
        record._referenceDistance = _bScaleWithDistance ? _referenceDistance : 0.0f;
        record._flags             = _bClampToScreenEdge ? static_cast<uint32>( CanvasMarkerFlag::Clamp ) : 0u;
        record._worldOffset       = _worldOffset;
        // GPU 가 변환을 가진 메시(주 씬 컴포넌트가 곧 메시)면 프리미티브 번호를 실어 렌더러가 GPUScene 인스턴스 변환을 읽게 한다 — GPU 가 옮기는 인스턴스(회전 시드 · 입자)의 위치는 게임 스레드가 모른다.
        // 월드 점은 그대로 싣는다: 인스턴스 칸이 아직 없는 프레임(로드 중 · 걸러짐 · 반투명)은 이 점을 쓴다.
        const MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr && static_cast<const SceneComponent*>( pMesh ) == pScene )
            record._primitiveIndex = pMesh->getPrimitiveIndex();
        pService->getMarkers().setGPUMarker( _gpuAnchor, record );
    }

    WidgetMarkerPlacement WidgetComponent::computeMarkerPlacement( const float4x4& viewProjection, const float3& cameraPosition, const float3& worldPosition,
                                                                   const float2& viewportSize ) const
    {
        using Internal = WidgetComponentInternal;
        WidgetMarkerPlacement placement{};
        placement._distance = float3::getDistance( cameraPosition, worldPosition );
        if ( _maxDistance > 0.0f && placement._distance > _maxDistance )
        {
            placement._bVisible = SW_FALSE;
            return placement;
        }
        if ( _bScaleWithDistance && placement._distance > 0.0f )
            placement._scale = MathUtil::clamp( _referenceDistance / placement._distance, Internal::kMinDistanceScale, Internal::kMaxDistanceScale );

        const float4 clip    = float4::transform( float4{ worldPosition._x, worldPosition._y, worldPosition._z, 1.0f }, viewProjection );
        const bool   bBehind = clip._w < Internal::kMinClipW;
        const float2 center{ viewportSize._x * 0.5f, viewportSize._y * 0.5f };
        float2       screen{};
        if ( bBehind == false )
        {
            // NDC(y 위가 +) → UI 단위(y 아래가 +).
            const float32 invW = 1.0f / clip._w;
            screen             = float2{ ( clip._x * invW * 0.5f + 0.5f ) * viewportSize._x, ( 0.5f - clip._y * invW * 0.5f ) * viewportSize._y };
        }
        screen._x += _screenOffset._x;
        screen._y += _screenOffset._y;
        const bool bOnScreen = bBehind == false && 0.0f <= screen._x && screen._x <= viewportSize._x && 0.0f <= screen._y && screen._y <= viewportSize._y;
        if ( bOnScreen )
        {
            placement._position = screen;
            return placement;
        }
        if ( _bClampToScreenEdge == false )
        {
            placement._bVisible = SW_FALSE;
            return placement;
        }
        // 가장자리에 붙인다. 화면 가운데에서 그 점 쪽으로 가다가 안쪽 사각형 변에 닿는 위치다. 카메라 뒤면 나누기 전 클립 좌표의 방향을 쓴다
        // (오른쪽 뒤면 오른쪽 변에 붙이는데, 그쪽으로 도는 것이 가깝기 때문이다).
        float2 direction = bBehind ? float2{ clip._x, -clip._y } : float2{ screen._x - center._x, screen._y - center._y };
        if ( direction._x == 0.0f && direction._y == 0.0f )
            direction = float2{ 0.0f, 1.0f };
        const float32 halfWidth  = MathUtil::max( 0.0f, center._x - Internal::kEdgeMargin );
        const float32 halfHeight = MathUtil::max( 0.0f, center._y - Internal::kEdgeMargin );
        const float32 scaleX     = direction._x != 0.0f ? halfWidth / MathUtil::abs( direction._x ) : MathUtil::kMaxFloat;
        const float32 scaleY     = direction._y != 0.0f ? halfHeight / MathUtil::abs( direction._y ) : MathUtil::kMaxFloat;
        const float32 reach      = MathUtil::min( scaleX, scaleY );
        placement._position      = float2{ center._x + direction._x * reach, center._y + direction._y * reach };
        placement._bClamped      = SW_TRUE;
        // UI 는 y 아래가 +이므로 위(0, -1)가 0 도, 오른쪽(1, 0)이 90 도다.
        placement._edgeAngle = MathUtil::atan2( direction._x, -direction._y );
        return placement;
    }

    void WidgetComponent::makeGPUMarkerView( const WidgetMarkerView& view, const float2& viewportSize, CanvasMarkerView& outView )
    {
        using Internal            = WidgetComponentInternal;
        outView                   = CanvasMarkerView{};
        outView._viewProjection   = view._gpuViewProjection;
        outView._cameraPosition   = view._gpuCameraPosition;
        outView._viewportSize     = viewportSize;
        outView._edgeMargin       = Internal::kEdgeMargin;
        outView._minClipW         = Internal::kMinClipW;
        outView._minDistanceScale = Internal::kMinDistanceScale;
        outView._maxDistanceScale = Internal::kMaxDistanceScale;
    }

    void WidgetComponent::updateScreenMarker( const UIViewport& viewport, WidgetMarkerView& inoutView )
    {
        if ( _markerWidget == kInvalidWidgetID || viewport._physicalSize._y <= 0.0f )
            return;
        GameObject&              owner    = getOwner();
        const GameObjectManager* pManager = owner.getManager();
        if ( pManager != inoutView._pManager )
        {
            inoutView._pManager = pManager;
            inoutView._pCamera  = pManager != nullptr ? pManager->getCameraRegistry().selectCamera( CameraRole::Game ) : nullptr;
            if ( inoutView._pCamera != nullptr )
            {
                inoutView._viewProjection = inoutView._pCamera->getViewProjectionMatrix( viewport._physicalSize._x / viewport._physicalSize._y );
                inoutView._cameraPosition = inoutView._pCamera->getCameraPosition();
            }
        }
        const SceneComponent* pScene        = owner.getPrimarySceneComponent();
        const bool            bMarkerHidden = pScene == nullptr || inoutView._pCamera == nullptr || isActiveInHierarchy() == false || _bHidden == SW_TRUE || shouldShowMarker() == false;
        // GPU 투영 — 프레임의 공용 카메라는 첫 GPU 마커의 관리자 것이다(패킷의 값이 하나). 다른 관리자의 마커는 CPU 투영으로 남는다.
        const bool bCameraReady  = inoutView._pCamera != nullptr;
        const bool bManagerUnset = bCameraReady && inoutView._pGPUManager == nullptr;
        const bool bGPUProjected = isGPUProjected();
        if ( bManagerUnset && bGPUProjected )
        {
            inoutView._pGPUManager       = pManager;
            inoutView._gpuViewProjection = inoutView._viewProjection;
            inoutView._gpuCameraPosition = inoutView._cameraPosition;
        }
        const bool bGPU = bGPUProjected && ( bCameraReady == false || inoutView._pGPUManager == pManager );
        if ( bGPU )
        {
            updateGPUMarker( pScene, bMarkerHidden );
            return;
        }
        releaseGPUMarker(); // GPU 에서 CPU 투영으로 돌아왔다(설정을 껐거나 다른 관리자 · 기능이 붙었다)
        if ( bMarkerHidden )
        {
            WidgetMarkerPlacement hidden{};
            hidden._bVisible = SW_FALSE;
            applyPlacementOn( inoutView._pMarkerScreen, hidden );
            return;
        }
        const float3          anchor    = pScene->getWorldPosition() + _worldOffset;
        WidgetMarkerPlacement placement = computeMarkerPlacement( inoutView._viewProjection, inoutView._cameraPosition, anchor, viewport._size );
        const bool            bOnScreen = placement._bVisible == SW_TRUE && placement._bClamped == SW_FALSE && placement._distance > 0.0f;
        if ( _bOccludedByPhysics && bOnScreen )
        {
            // 벽에 가려지면 숨긴다. 가장자리에 붙은 마커는 화면 밖 점이라 가림을 따지지 않는다(방향 화살표다).
            const float3 toAnchor = ( anchor - inoutView._cameraPosition ) * ( 1.0f / placement._distance );
            if ( isRayBlockedByPhysics( inoutView._cameraPosition, toAnchor, placement._distance ) )
                placement._bVisible = SW_FALSE;
        }
        applyPlacementOn( inoutView._pMarkerScreen, placement );
    }

    void WidgetComponent::applyPlacement( const WidgetMarkerPlacement& placement )
    {
        applyPlacementOn( _pUIService != nullptr ? _pUIService->getMarkers().findScreen() : nullptr, placement );
    }

    void WidgetComponent::applyPlacementOn( const UIScreen* pScreen, const WidgetMarkerPlacement& placement )
    {
        Widget* pMarker = _pUIService != nullptr && pScreen != nullptr ? _markerCache.find( *pScreen, _markerWidget ) : nullptr;
        if ( pMarker == nullptr )
            return;
        if ( placement._bVisible == SW_FALSE )
        {
            pMarker->setVisibility( WidgetVisibility::Collapsed );
            return;
        }
        pMarker->setVisibility( WidgetVisibility::HitTestInvisible ); // 마커는 클릭을 막지 않는다

        // 위치와 배율은 화면 앵커가 정한다(셰이더가 옮긴다). 위젯은 피벗이 앵커 점(원점)에 오도록 배치하므로, 움직여도 다시 배치하거나 칠하지 않는다.
        _pUIService->getMarkers().setAnchor( pMarker->getPaintAnchor(), placement._position, placement._scale );
        applyMarkerSlot( *pMarker );
        onMarkerPlaced( *pMarker, placement );
    }

    void WidgetComponent::applyMarkerSlot( Widget& marker )
    {
        _bGPUSlotDirty = SW_FALSE;
        // 고정 크기면 그 크기를 쓴다(레이아웃 경계). 아니면 지난 원하는 크기로 피벗을 맞춘다 — 슬롯은 크기가 바뀔 때만 바뀐다.
        const bool       bFixed = _drawSize._x > 0.0f && _drawSize._y > 0.0f;
        const float2     size   = bFixed ? _drawSize : marker.getDesiredSize();
        WidgetLayoutSlot slot   = marker.getLayoutSlot();
        const float2     topLeft{ -_pivot._x * size._x, -_pivot._y * size._y };
        const float2     bottomRight{ topLeft._x + size._x, topLeft._y + size._y };
        const bool       bSlotChanged = slot._offsetMin != topLeft || slot._offsetMax != bottomRight || slot._anchorMin != float2{} || slot._anchorMax != float2{} ||
                                  slot._bAutoSize != ( bFixed == false ) || slot._widthOverride != ( bFixed ? size._x : 0.0f ) ||
                                  slot._heightOverride != ( bFixed ? size._y : 0.0f );
        if ( bSlotChanged )
        {
            slot._anchorMin      = float2{};
            slot._anchorMax      = float2{};
            slot._offsetMin      = topLeft;
            slot._offsetMax      = bottomRight;
            slot._bAutoSize      = bFixed == false;
            slot._widthOverride  = bFixed ? size._x : 0.0f;
            slot._heightOverride = bFixed ? size._y : 0.0f;
            marker.setLayoutSlot( slot );
        }
    }

    void WidgetComponent::onMarkerPlaced( Widget& /*marker*/, const WidgetMarkerPlacement& /*placement*/ )
    {
    }

    bool WidgetComponent::shouldShowMarker()
    {
        return true;
    }

    float2 WidgetComponent::getWorldTextureSize() const
    {
        if ( _drawSize._x > 0.0f && _drawSize._y > 0.0f )
            return float2{ MathUtil::ceil( _drawSize._x ), MathUtil::ceil( _drawSize._y ) };
        return float2{ WidgetComponentInternal::kDefaultWorldWidth, WidgetComponentInternal::kDefaultWorldHeight };
    }

    void WidgetComponent::updateWorldCanvas( const UILayoutContext& baseLayout, const UIPaintContext& basePaint )
    {
        if ( _space != WidgetSpace::World || _worldTree == nullptr )
            return;
        // 텍스처 픽셀은 UI 단위다(배율 1). 안전 영역은 없다. 글자 배율과 방향은 화면 UI 와 같다.
        const float2    size       = getWorldTextureSize();
        UILayoutContext layout     = baseLayout;
        layout._viewportSize       = size;
        layout._safeInsets         = float4{};
        layout._uiScale            = 1.0f;
        const uint32 measuredCount = UILayoutPass::update( *_worldTree, layout );

        UIPaintContext paint = basePaint;
        paint._uiScale       = 1.0f;
        _pWorldOutput->paintTree( *_worldTree, measuredCount, paint, size ); // 내용이 바뀐 프레임만 새 공유 목록과 번호를 낸다
    }

    void WidgetComponent::appendWorldCanvas( vector<CanvasTargetDrawList>& inoutListTarget ) const
    {
        if ( _space != WidgetSpace::World || _worldTree == nullptr )
            return;
        CanvasTargetDrawList& target = inoutListTarget.emplace_back();
        target._targetPath           = _worldTargetName;
        target._pList                = _pWorldOutput->getSharedCanvas(); // 칠할 때 대상 크기를 텍스처 크기로 정했다(`updateWorldCanvas`)
        target._clearColor           = float4{};
        target._contentRevision      = _pWorldOutput->getRevision();
    }

    bool WidgetComponent::computeWorldQuadMatrix( float4x4& outMatrix ) const
    {
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return false;
        // 사각형 오브젝트는 오너의 자식이고 로컬 스케일만 `_worldSize` 다(`createWorldQuad`) — 행벡터 규약이라 로컬 × 부모 순서다.
        const float3 scale = getWorldQuadScale();
        outMatrix          = float4x4::makeScale( scale._x, scale._y, scale._z ) * pScene->getWorldMatrix();
        return true;
    }

    bool WidgetComponent::isRayBlockedByPhysics( const float3& origin, const float3& direction, float32 distance ) const
    {
        const GameObject&        owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return false;
        const IPhysicsScene3D* pPhysics = pManager->getSubsystem<ScenePhysicsSubsystem>().findScene3D();
        if ( pPhysics == nullptr )
            return false;
        PhysicsQueryFilter filter{};
        filter._ignoreUserData = owner.getObjectID();
        PhysicsCastHit3D hit{};
        if ( pPhysics->raycast( origin, direction, distance, filter, hit ) == false )
            return false;
        return hit._distance < distance - WidgetComponentInternal::kOcclusionTolerance;
    }

    bool WidgetComponent::pickWorld( const Ray& ray, bool bRequireInside, WorldWidgetHit& outHit ) const
    {
        float4x4 quadWorld{};
        if ( canAcceptWorldInput() == false || computeWorldQuadMatrix( quadWorld ) == false )
            return false;
        if ( WorldWidgetHit::intersectQuad( quadWorld, ray, getWorldTextureSize(), bRequireInside, outHit ) == false )
            return false;
        return _bOccludedByPhysics == false || isRayBlockedByPhysics( ray._origin, ray._direction, outHit._distance ) == false;
    }

    UIPointerResult WidgetComponent::dispatchWorldPointer( const UIPointerEvent& event )
    {
        if ( canAcceptWorldInput() == false )
            return UIPointerResult{};
        return _worldPointer.process( *_worldTree, event );
    }

    void WidgetComponent::clearWorldHover()
    {
        _worldPointer.clearHover();
    }

    void WidgetComponent::createWorldQuad()
    {
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || _worldQuad.isValid() )
            return;
        // 스프라이트 사각형(양면, 단위 크기)에 렌더 텍스처를 읽는 머티리얼 인스턴스를 붙인다. 캔버스는 프리멀티플라이로 그리므로 셰이더가 직선 알파로 되돌린다.
        StringBuilder<constant::buffer::kMax256> quadName;
        quadName.appendFormat( "%#_WidgetQuad", owner.getName().c_str() );
        GameObject*    pQuad = pManager->createGameObject( hashed_string( quadName.c_str() ) );
        MeshComponent* pMesh = pQuad != nullptr ? pQuad->addComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return;
        pQuad->setTransient( true );           // 세운 쪽이 다시 세우는 파생 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
        (void)pQuad->attachToParent( &owner ); // 방금 만든 같은 씬의 사각형이라 거부될 이유가 없다(틱 중이면 미뤄진다)
        // 렌더 텍스처 크기는 처음 만드는 쪽이 정한다. 머티리얼 인스턴스(렌더 스레드)가 캔버스보다 먼저 빌려도 위젯 크기로 만들어지도록 먼저 알린다.
        const float2  textureSize   = getWorldTextureSize();
        AssetManager* pAssetManager = pManager->getSceneEngineSubsystems()._pAssetManager;
        if ( pAssetManager != nullptr )
        {
            pAssetManager->getAssetCache<TextureCache>().getRenderTargetDeclarationSink().declareRenderTarget( getRenderTargetPath(), static_cast<uint32>( textureSize._x ),
                                                                                                               static_cast<uint32>( textureSize._y ), RenderTargetColorSpace::DisplaySignal );
        }
        pMesh->setMeshID( "Sprite" );
        pMesh->setMaterialPath( SpriteRenderUtil::getSpriteMaterialPath().c_str() );
        pMesh->setLocalScale( getWorldQuadScale() );
        if ( pMesh->getMaterial() != nullptr )
        {
            shared_ptr<MaterialInstance> instance = MaterialInstance::create( pMesh->getMaterial() );
            instance->setTextureParameter( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::AlbedoMap ), getRenderTargetPath() );
            (void)instance->setParameter( hashed_string( "_premultipliedTexture" ), "1" ); // 셰이더 값 칸이다(키워드 아님) — sprite_2d.material 이 선언한다
            pMesh->setMaterialInstance( std::move( instance ) );
        }
        _worldQuad = pQuad->getHandle();
    }

    void WidgetComponent::destroyWorldQuad()
    {
        if ( _worldQuad.isValid() == false )
            return;
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            pManager->destroyGameObject( _worldQuad ); // 이미 사라진 사각형이면 할 일이 없다
        _worldQuad = GameObjectHandle{};
    }

    void WidgetComponent::applyWorldQuadScale()
    {
        GameObjectManager* pManager = _worldQuad.isValid() ? findMutableManager() : nullptr;
        GameObject*        pQuad    = pManager != nullptr ? pManager->resolveGameObject( _worldQuad ) : nullptr;
        MeshComponent*     pMesh    = pQuad != nullptr ? pQuad->getComponent<MeshComponent>() : nullptr;
        if ( pMesh != nullptr )
            pMesh->setLocalScale( getWorldQuadScale() );
    }

    void WidgetComponent::setWorldSize( const float2& worldSize )
    {
        _worldSize = worldSize;
        applyWorldQuadScale();
    }

    void WidgetComponent::onPropertyChanged( hashed_string propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        static const hashed_string s_worldSizeName( "_worldSize" );
        if ( propertyName == s_worldSizeName )
            applyWorldQuadScale();
    }
} // namespace sw
