#include "pch.h"

#include "Engine/UI/World/UIWidgetComponentSubsystem.h"

#include "Core/Math/Ray.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Serialization/Compose/AssetTags.h"
#include "Engine/UI/Document/UIBindingDef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/World/WidgetComponent.h"
#include "Engine/UI/World/WorldWidgetHit.h"

#include "Foundation/Reflection/HasStaticType.h"

#include <utility>

namespace sw
{
    UIWidgetComponentSubsystem::UIWidgetComponentSubsystem()
        : _pUI{ nullptr }
        , _listComponent{}
        , _markers{}
        , _worldPointer{}
        , _pointerSubscription{}
        , _beforeLayoutSubscription{}
        , _afterPaintSubscription{}
    {
    }

    UIWidgetComponentSubsystem::~UIWidgetComponentSubsystem() = default;

    SubsystemInitResult UIWidgetComponentSubsystem::initializeSubsystem()
    {
        _pUI                      = &engine::getSubsystem<UISubsystem>();
        _pointerSubscription      = _pUI->onPointerProcessed().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &UIWidgetComponentSubsystem::processWorldPointer, this ) );
        _beforeLayoutSubscription = _pUI->onUpdateBeforeLayout().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &UIWidgetComponentSubsystem::updateScreenMarkers, this ) );
        _afterPaintSubscription   = _pUI->onUpdateAfterPaint().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &UIWidgetComponentSubsystem::updateAfterPaint, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void UIWidgetComponentSubsystem::shutdownSubsystem()
    {
        _afterPaintSubscription.reset();
        _beforeLayoutSubscription.reset();
        _pointerSubscription.reset();
        // 위젯 컴포넌트가 이 서비스보다 오래 남을 수 있으므로 등록과 마커를 잊게 한다(그 뒤 소멸자가 이 서비스를 부르지 않게).
        for ( WidgetComponent* pComponent : _listComponent )
        {
            _worldPointer.untrackComponent( *pComponent );
            pComponent->removeUIService();
        }
        _listComponent.clear();
        // 화면 스택은 아직 있다(이것이 먼저 내려간다) — 마커 화면을 닫는다.
        _markers.clear();
        _pUI = nullptr;
    }

    span<const utf8* const> UIWidgetComponentSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { UISubsystem::kSubsystemName };
        return kArrDependency;
    }

    const UIEngineDocuments& UIWidgetComponentSubsystem::getEngineDocuments() const
    {
        SW_ASSERT( _pUI != nullptr );
        return _pUI->getEngineDocuments();
    }

    unique_ptr<Widget> UIWidgetComponentSubsystem::instantiateDocument( string_view documentPath )
    {
        UIDocumentCacheSubsystem&                         documents = engine::getSubsystem<UIDocumentCacheSubsystem>();
        const expected<shared_ptr<const UIDocumentAsset>> document  = documents.acquire( documentPath );
        vector<UIBindingDef>                              listBinding;
        // 화면 공간 내용은 마커 화면의 루트 캔버스(깊이 1) 아래에 붙는다(`addScreenMarker`). 월드 공간은 자기 트리의 루트라 더 얕다.
        constexpr uint32             kMarkerParentDepth = 1;
        expected<unique_ptr<Widget>> built              = document.has_value() ? ( **document ).instantiate( documents, AssetTagSet{}, listBinding, kMarkerParentDepth ) : unexpected( document.error() );
        if ( built.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UIWidgetComponents.DocumentFailed", "[UI] Widget component document failed: %# (%#)", built.error().message(), built.error().detail() );
            return {};
        }
        if ( listBinding.empty() == false || ( *document )->_listStyleSheet.empty() == false )
        {
            SW_LOG_ERROR_ID( "UIWidgetComponents.DocumentNeedsScreen", "[UI] Widget component document '%#' has bindings or style sheets - they need a screen of their own", ( *document )->_path );
            return {};
        }
        return std::move( *built );
    }

    void UIWidgetComponentSubsystem::registerComponent( WidgetComponent& component )
    {
        for ( const WidgetComponent* pExisting : _listComponent )
        {
            if ( pExisting == &component )
                return;
        }
        _listComponent.push_back( &component );
    }

    void UIWidgetComponentSubsystem::unregisterComponent( WidgetComponent& component )
    {
        for ( size_t index = 0; index < _listComponent.size(); ++index )
        {
            if ( _listComponent[index] == &component )
            {
                _worldPointer.untrackComponent( component );
                _listComponent.erase( _listComponent.begin() + static_cast<ptrdiff_t>( index ) );
                return;
            }
        }
    }

    WidgetID UIWidgetComponentSubsystem::addScreenMarker( unique_ptr<Widget> widget )
    {
        if ( widget == nullptr )
            return kInvalidWidgetID;
        UIScreen* pMarkers = _markers.findScreen();
        if ( pMarkers == nullptr )
        {
            unique_ptr<CanvasPanel> root = make_unique<CanvasPanel>();
            root->setVisibility( WidgetVisibility::SelfHitTestInvisible ); // 빈 곳 클릭은 아래(게임)로 넘긴다
            UIScreenDef desc{};
            desc._layer       = UILayer::HUD;
            desc._bTakesFocus = false;
            desc._bShowCursor = false;
            _markers.setScreen( UIOwnedScreen( *_pUI, _pUI->pushScreen( sw::make_unique<UIScreen>( desc, std::move( root ) ) ) ) );
            pMarkers = _markers.findScreen();
        }
        PanelWidget* pRoot = castTo<PanelWidget>( pMarkers->getTree().getRoot() );
        if ( pRoot == nullptr )
            return kInvalidWidgetID;
        // 앵커 번호를 준다(뗀 마커의 번호부터). 첫 위치는 붙인 쪽이 정한다 — 그 전에는 위젯이 접혀 있다.
        widget->setPaintAnchor( _markers.allocateAnchor() );
        return pRoot->addChild( std::move( widget ) )->getID();
    }

    void UIWidgetComponentSubsystem::removeScreenMarker( WidgetID widget )
    {
        UIScreen*    pMarkers = _markers.findScreen();
        Widget*      pWidget  = pMarkers != nullptr ? pMarkers->getTree().findWidgetByID( std::move( widget ) ) : nullptr;
        PanelWidget* pRoot    = pWidget != nullptr ? pWidget->getParent() : nullptr;
        if ( pRoot == nullptr )
            return;
        _markers.releaseAnchor( pWidget->getPaintAnchor() );
        (void)pRoot->removeChild( pWidget ); // 부모에서 찾은 위젯이므로 항상 제거된다
        if ( pRoot->getChildCount() == 0 )
            _markers.removeScreen();
    }

    Widget* UIWidgetComponentSubsystem::findScreenMarker( WidgetID widget ) const
    {
        const UIScreen* pMarkers = _markers.findScreen();
        return pMarkers != nullptr ? pMarkers->getTree().findWidgetByID( std::move( widget ) ) : nullptr;
    }

    bool UIWidgetComponentSubsystem::routeWorldPointer( const Ray& ray, const UIPointerEvent& event )
    {
        return _worldPointer.route( _listComponent, ray, event );
    }

    void UIWidgetComponentSubsystem::appendWorldCanvases( vector<CanvasTargetDrawList>& inoutListTarget ) const
    {
        for ( const WidgetComponent* pComponent : _listComponent )
        {
            pComponent->appendWorldCanvas( inoutListTarget );
        }
    }

    void UIWidgetComponentSubsystem::processWorldPointer( [[maybe_unused]] RealSeconds unscaledDeltaTime )
    {
        // 입력을 켠 World 위젯이 하나도 없으면 광선을 만들 필요가 없다. 호버가 남아 있으면 푼다.
        const WidgetComponent* pAnchorComponent = nullptr;
        for ( const WidgetComponent* pComponent : _listComponent )
        {
            if ( pComponent->canAcceptWorldInput() )
            {
                pAnchorComponent = pComponent;
                break;
            }
        }
        UIInputRouter&    input       = _pUI->getInputRouter();
        const UIViewport& viewport    = _pUI->getViewport();
        const bool        bLocked     = input.getInputManager()->isMouseLockActive();
        const bool        bNoViewport = viewport._physicalSize._y <= 0.0f;
        const bool        bCannotAim  = bLocked || bNoViewport;
        if ( pAnchorComponent == nullptr || bCannotAim )
        {
            _worldPointer.releaseHover();
            return;
        }
        // 카메라는 입력을 켠 첫 위젯의 씬 것을 쓴다(한 UI 시스템은 한 게임 씬의 UI 다).
        const GameObject*        pOwner   = pAnchorComponent->getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const CameraComponent*   pCamera  = pManager != nullptr ? pManager->getCameraRegistry().selectCamera( CameraRole::Game ) : nullptr;
        if ( pCamera == nullptr )
        {
            _worldPointer.releaseHover();
            return;
        }
        const float4x4 inverseViewProjection = pCamera->getViewProjectionMatrix( viewport._physicalSize._x / viewport._physicalSize._y ).inverse();
        for ( const UIRoutedPointerEvent& routed : input.getFramePointerEvents() )
        {
            if ( routed._bOverScreenWidget == SW_TRUE )
            {
                _worldPointer.releaseHover(); // 화면 위젯이 World 위젯을 가린다
                continue;
            }
            Ray ray{};
            if ( WorldWidgetHit::makeRay( inverseViewProjection, routed._event._position, viewport._size, ray ) == false )
                continue;
            const bool bHandled = _worldPointer.route( _listComponent, ray, routed._event );
            // 위젯이 처리한 누름 · 뗌은 게임이 받지 않게 소비한다(화면 위젯과 같은 규칙).
            const bool bButtonEvent = routed._event._kind == UIPointerEventKind::Down || routed._event._kind == UIPointerEventKind::Up;
            if ( bHandled && bButtonEvent )
                input.getConsumption().consumeMouseButton( routed._event );
        }
    }

    void UIWidgetComponentSubsystem::updateScreenMarkers( [[maybe_unused]] RealSeconds unscaledDeltaTime )
    {
        SW_PROFILE_SCOPE( "GT.UI.Markers" );
        const UIViewport& viewport = _pUI->getViewport();
        WidgetMarkerView  view{}; // 카메라와 뷰 · 투영은 관리자마다 한 번 구한다
        for ( WidgetComponent* pComponent : _listComponent )
        {
            pComponent->updateScreenMarker( viewport, view );
        }
        // GPU 투영 마커의 공용 카메라 — 켜진 마커가 있을 때만 패킷에 실린다(`UIScreenMarkers::getGPUMarkerCount`).
        if ( view._pGPUManager != nullptr )
        {
            CanvasMarkerView gpuView{};
            WidgetComponent::makeGPUMarkerView( view, viewport._size, gpuView );
            _markers.setGPUMarkerView( gpuView, view._pGPUManager );
        }
    }

    void UIWidgetComponentSubsystem::updateAfterPaint( [[maybe_unused]] RealSeconds unscaledDeltaTime )
    {
        // 앵커는 사각형과 따로 프레임마다 낸다(움직인 마커가 그리기 목록 번호를 올리지 않는다). 배율은 그리기와 같은 값이다(`UISubsystem::makePaintContext`).
        const float32 uiScale = _pUI->getViewport()._uiScale;
        _markers.publishCanvasAnchors( uiScale > 0.0f ? uiScale : 1.0f );
        // 월드 공간 위젯: 컴포넌트마다 자기 트리를 렌더 텍스처 크기(배율 1)로 배치하고 칠한다.
        if ( _listComponent.empty() )
            return;
        const UILayoutContext layout = _pUI->makeLayoutContext();
        const UIPaintContext  paint  = _pUI->makePaintContext();
        for ( WidgetComponent* pComponent : _listComponent )
        {
            pComponent->updateWorldCanvas( layout, paint );
        }
    }
} // namespace sw

namespace sw
{
    // 위젯 컴포넌트(화면 마커 · World 위젯) — 포인터 뒤 · 레이아웃 앞 · 그리기 뒤 칸에 건다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( UIWidgetComponentSubsystem, GameVisible, Process, Startup, (), SW_ENGINE_DEFAULT_FACTORY( UIWidgetComponentSubsystem ) );
} // namespace sw

namespace sw
{
    UIWorldPointerRouter::UIWorldPointerRouter()
        : _pHovered{ nullptr }
        , _pCaptured{ nullptr }
        , _lastPoint{}
    {
    }

    float2 UIWorldPointerRouter::resolveCapturedPoint( bool bHitPlane, const WorldWidgetHit& hit, const float2& lastPoint )
    {
        return bHitPlane ? hit._point : lastPoint;
    }

    bool UIWorldPointerRouter::route( const vector<WidgetComponent*>& listComponent, const Ray& ray, UIPointerEvent event )
    {
        WidgetComponent* pTarget = nullptr;
        WorldWidgetHit   hit{};
        if ( _pCaptured != nullptr )
        {
            // 끌기 중이다. 광선이 사각형을 벗어나도 평면 위의 점을, 평면을 빗나가면 마지막 점을 그 위젯이 받는다.
            const bool bHitPlane = _pCaptured->pickWorld( ray, false, hit );
            hit._point           = resolveCapturedPoint( bHitPlane, hit, _lastPoint );
            pTarget              = _pCaptured;
        }
        else
        {
            float32 nearest = 0.0f;
            for ( WidgetComponent* pComponent : listComponent )
            {
                WorldWidgetHit candidate{};
                if ( pComponent->pickWorld( ray, true, candidate ) == false )
                    continue;
                if ( pTarget == nullptr || candidate._distance < nearest )
                {
                    pTarget = pComponent;
                    hit     = candidate;
                    nearest = candidate._distance;
                }
            }
        }

        if ( pTarget != _pHovered )
        {
            if ( _pHovered != nullptr && _pHovered != _pCaptured )
                _pHovered->clearWorldHover();
            _pHovered  = pTarget;
            _lastPoint = hit._point; // 새 위젯에 들어왔다 — 첫 이벤트의 변화량은 0
        }
        if ( pTarget == nullptr )
            return false;

        event._position              = hit._point;
        event._delta                 = float2{ hit._point._x - _lastPoint._x, hit._point._y - _lastPoint._y };
        _lastPoint                   = hit._point;
        const UIPointerResult result = pTarget->dispatchWorldPointer( event );
        _pCaptured                   = pTarget->isWorldPointerCaptured() ? pTarget : nullptr;
        return result._bHandled == SW_TRUE;
    }

    void UIWorldPointerRouter::releaseHover()
    {
        if ( _pHovered != nullptr && _pHovered != _pCaptured )
            _pHovered->clearWorldHover();
        _pHovered = _pCaptured;
    }

    void UIWorldPointerRouter::untrackComponent( const WidgetComponent& component )
    {
        if ( _pHovered == &component )
            _pHovered = nullptr;
        if ( _pCaptured == &component )
            _pCaptured = nullptr;
    }
} // namespace sw
