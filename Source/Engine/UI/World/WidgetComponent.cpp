#include "pch.h"

#include "Engine/UI/World/WidgetComponent.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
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
#include "Engine/UI/WidgetTree/UIPointerState.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/World/UIScreenMarkers.h"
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

#include "Foundation/Base/GameObjectHandle.h"

namespace sw
{
    /// true 면 화면 마커의 월드 → 화면 투영을 렌더러의 컴퓨트(`canvas_marker.hlsl`)가 합니다(`WidgetComponent::isGPUProjected` 조건을 만족하는 마커만).
    /// 켜려면 엔진 셰이더를 쿠킹해야 하고 컴퓨트 능력이 있는 백엔드여야 한다(없으면 렌더러가 오류를 남기고 마커를 그리지 않는다 — CPU 투영으로 대신하지 않는다).
    SW_GLOBAL_VARIABLE( bool, gv_uiMarkerGpuProjection, false, "화면 마커(이름표 · HP 바)의 화면 투영을 GPU 컴퓨트로 한다 — 마커 2,000 개 이상에서 GT.UI.Markers 를 줄인다(컴퓨트 백엔드 + 쿠킹된 canvas_marker 셰이더 필요)" );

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

            /** @brief `content[/<이름>].<프로퍼티>` 의 위젯과 실수 프로퍼티를 찾습니다. 섞을 수 없는(글 · 정수) 프로퍼티면 nullptr 입니다. */
            static Widget* findContentProperty( Widget* pContent, const string_view path, UIAnimatedProperty& outProperty )
            {
                const size_t dot = path.find( '.' );
                if ( pContent == nullptr || dot == string_view::npos )
                    return nullptr;
                const string_view target  = path.substr( 0, dot ).substr( kContentPrefix.size() );
                Widget*           pWidget = pContent;
                if ( target.empty() == false )
                    pWidget = target.front() == '/' ? pContent->findDescendant( hashed_string( target.substr( 1 ) ) ) : nullptr;
                if ( pWidget == nullptr || pWidget->getTypeInfo() == nullptr )
                    return nullptr;
                const expected<void> resolved = UIAnimatedProperty::resolve( *pWidget->getTypeInfo(), path.substr( dot + 1 ), outProperty );
                return resolved.has_value() && outProperty._componentCount > 0 ? pWidget : nullptr;
            }

            /**
             * @brief @p widget 의 씬이 받은 엔진 범위(`SceneEngineSubsystems::_pEngineSubsystems`)에서 찾은 위젯 컴포넌트 서비스입니다. 서버처럼 없거나 시작 전이면 nullptr 입니다.
             * @details 전역 표(`engine::EngineScopeUtil::findSubsystem`)를 다시 찾지 않는다 — 씬 쪽은 만들 때 받은 묶음만 본다(`SceneEngineSubsystems.h` 머리말).
             */
            static UIWidgetComponentSubsystem* findWidgetSubsystem( const WidgetComponent& widget )
            {
                const GameObjectManager* pManager = widget.findManager();
                if ( pManager == nullptr )
                    return nullptr;
                UIWidgetComponentSubsystem* pService = ISubsystemLocator::findSubsystemFrom<UIWidgetComponentSubsystem>( pManager->getSceneEngineSubsystems()._pEngineSubsystems );
                return pService != nullptr && pService->isActive() ? pService : nullptr;
            }
        };
    } // namespace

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

    WidgetComponent::ScreenMarker::ScreenMarker()
        : _pMarkers{ nullptr }
        , _widget{ kInvalidWidgetID }
        , _cache{}
        , _gpuDrawSize{}
        , _gpuPivot{}
        , _gpuAnchor{ 0 }
        , _gpuState{ GPUState::Off }
    {
    }

    void WidgetComponent::ScreenMarker::attach( UIScreenMarkers& markers, unique_ptr<Widget> content )
    {
        // 첫 위치가 정해지기 전에는 접어 둔다(왼쪽 위에 한 프레임 보이지 않게 하기 위해서다).
        content->setVisibility( WidgetVisibility::Collapsed );
        _widget = markers.add( std::move( content ) );
        if ( _widget != kInvalidWidgetID )
            _pMarkers = &markers;
    }

    void WidgetComponent::ScreenMarker::detach()
    {
        if ( _pMarkers == nullptr )
            return;
        releaseGPU(); // 마커 화면이 먼저 닫혀 `remove` 가 위젯을 못 찾아도 기록은 내린다
        _pMarkers->remove( _widget );
        *this = ScreenMarker{};
    }

    Widget* WidgetComponent::ScreenMarker::findWidget() const
    {
        return _pMarkers != nullptr ? _pMarkers->find( _widget ) : nullptr;
    }

    Widget* WidgetComponent::ScreenMarker::place( const UIScreen* pScreen, const WidgetMarkerPlacement& placement, const float2& drawSize, const float2& pivot )
    {
        Widget* pWidget = pScreen != nullptr ? _cache.find( *pScreen, _widget ) : nullptr;
        if ( pWidget == nullptr )
            return nullptr;
        pWidget->setVisibility( WidgetVisibility::HitTestInvisible ); // 마커는 클릭을 막지 않는다

        // 위치와 배율은 화면 앵커가 정한다(셰이더가 옮긴다). 위젯은 피벗이 앵커 점(원점)에 오도록 배치하므로, 움직여도 다시 배치하거나 칠하지 않는다.
        _pMarkers->setAnchor( pWidget->getPaintAnchor(), placement._position, placement._scale );
        applySlot( *pWidget, drawSize, pivot );
        return pWidget;
    }

    void WidgetComponent::ScreenMarker::hide( const UIScreen* pScreen )
    {
        Widget* pWidget = pScreen != nullptr ? _cache.find( *pScreen, _widget ) : nullptr;
        if ( pWidget != nullptr )
            pWidget->setVisibility( WidgetVisibility::Collapsed );
    }

    void WidgetComponent::ScreenMarker::placeOnGPU( const CanvasMarkerRecord& record, const float2& drawSize, const float2& pivot )
    {
        // 위젯은 보이기 시작하거나 슬롯이 바뀔 때만 만진다. 매 프레임 하는 일은 기록을 적는 것뿐이다.
        const bool bSlotChanged = _gpuDrawSize != drawSize || _gpuPivot != pivot;
        if ( _gpuState != GPUState::Visible || bSlotChanged )
        {
            Widget* pWidget = findWidget();
            if ( pWidget == nullptr )
                return;
            applySlot( *pWidget, drawSize, pivot );
            pWidget->setVisibility( WidgetVisibility::HitTestInvisible ); // 마커는 클릭을 막지 않는다
            _gpuDrawSize = drawSize;
            _gpuPivot    = pivot;
            _gpuAnchor   = pWidget->getPaintAnchor();
            _gpuState    = GPUState::Visible;
        }
        _pMarkers->setGPUMarker( _gpuAnchor, record );
    }

    void WidgetComponent::ScreenMarker::hideOnGPU()
    {
        if ( _gpuState == GPUState::Hidden )
            return;
        Widget* pWidget = findWidget();
        if ( pWidget == nullptr )
            return;
        pWidget->setVisibility( WidgetVisibility::Collapsed );
        _gpuAnchor = pWidget->getPaintAnchor();
        _gpuState  = GPUState::Hidden;
        _pMarkers->clearGPUMarker( _gpuAnchor );
    }

    void WidgetComponent::ScreenMarker::releaseGPU()
    {
        if ( _gpuState == GPUState::Off )
            return;
        _pMarkers->clearGPUMarker( _gpuAnchor );
        _gpuState = GPUState::Off;
    }

    void WidgetComponent::ScreenMarker::applySlot( Widget& widget, const float2& drawSize, const float2& pivot )
    {
        // 고정 크기면 그 크기를 쓴다(레이아웃 경계). 아니면 지난 원하는 크기로 피벗을 맞춘다 — 슬롯은 크기가 바뀔 때만 바뀐다.
        const bool       bFixed = drawSize._x > 0.0f && drawSize._y > 0.0f;
        const float2     size   = bFixed ? drawSize : widget.getDesiredSize();
        WidgetLayoutSlot slot   = widget.getLayoutSlot();
        const float2     topLeft{ -pivot._x * size._x, -pivot._y * size._y };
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
            widget.setLayoutSlot( slot );
        }
    }

    /**
     * @class WidgetComponent::WorldCanvas
     * @brief World 의 실행 상태입니다. 자기 위젯 트리와 포인터 상태, 렌더 텍스처에 칠한 그리기 목록, 그 텍스처를 보이는 사각형 오브젝트를 가집니다.
     * @details 화면 스택 밖의 트리라 포커스가 없고, 포인터는 위젯 컴포넌트 서비스가 광선으로 보낸다. 텍스처 · 사각형 크기는 컴포넌트가 제 칸에서 구해 넘긴다.
     */
    class WidgetComponent::WorldCanvas
    {
    public:
        /** @brief @p targetPath 는 위젯을 그릴 렌더 텍스처 경로입니다. */
        explicit WorldCanvas( string_view targetPath );

        /** @brief 콘텐츠를 바꿉니다(nullptr 이면 비운다). 기존 콘텐츠의 호버 · 잡기는 알림 없이 버린다. 이 트리의 이벤트 처리기 안에서 불러도 된다. */
        void    setContent( unique_ptr<Widget> content );
        Widget* getContent() const { return _tree.getRoot(); }

        /** @brief 트리를 @p textureSize 에 배치하고 칠합니다(배율 1). 내용이 바뀐 프레임만 새 공유 목록과 번호를 낸다. */
        void update( const UILayoutContext& baseLayout, const UIPaintContext& basePaint, const float2& textureSize );
        /** @brief 칠한 목록을 렌더 텍스처 대상으로 덧붙입니다. */
        void append( vector<CanvasTargetDrawList>& inoutListTarget ) const;

        UIPointerResult       dispatchPointer( const UIPointerEvent& event ) { return _pointer.process( _tree, event ); }
        UIPointerState&       getPointer() { return _pointer; }
        const UIPointerState& getPointer() const { return _pointer; }

        /** @brief 사각형(@p owner 의 자식 오브젝트: 스프라이트 사각형 메시와, 렌더 텍스처를 읽는 프리멀티플라이 스프라이트 머티리얼 인스턴스)을 만듭니다. 이미 있으면 아무것도 하지 않습니다. */
        void createQuad( GameObject& owner, GameObjectManager& manager, const float2& textureSize, const float3& scale );
        /** @brief 사각형 오브젝트를 지웁니다. */
        void destroyQuad( GameObjectManager* pManager );
        /** @brief 만든 사각형 메시의 로컬 배율을 바꿉니다(없으면 아무것도 하지 않는다). */
        void applyQuadScale( GameObjectManager* pManager, const float3& scale );

    private:
        hashed_string    _targetName; ///< 렌더 텍스처 경로입니다. 프레임마다 모으는 `append` 가 글을 다시 만들지 않게 이름으로 든다.
        UIPointerState   _pointer;    ///< 호버와 포인터 잡기 상태입니다(광선 입력).
        WidgetTree       _tree;       ///< 위젯 트리입니다(루트는 콘텐츠).
        UICanvasOutput   _output;     ///< 그리기 목록 · 내용 번호입니다(텍스처 픽셀).
        GameObjectHandle _quad;       ///< 사각형 자식 오브젝트입니다.
    };

    WidgetComponent::WorldCanvas::WorldCanvas( string_view targetPath )
        : _targetName{ targetPath }
        , _pointer{}
        , _tree{}
        , _output{}
        , _quad{}
    {
    }

    void WidgetComponent::WorldCanvas::setContent( unique_ptr<Widget> content )
    {
        _pointer.removeTree( _tree );
        _tree.setRoot( std::move( content ) );
    }

    void WidgetComponent::WorldCanvas::update( const UILayoutContext& baseLayout, const UIPaintContext& basePaint, const float2& textureSize )
    {
        // 텍스처 픽셀은 UI 단위다(배율 1). 안전 영역은 없다. 글자 배율과 방향은 화면 UI 와 같다.
        UILayoutContext layout     = baseLayout;
        layout._viewportSize       = textureSize;
        layout._safeInsets         = float4{};
        layout._uiScale            = 1.0f;
        const uint32 measuredCount = UILayoutPass::update( _tree, layout );

        UIPaintContext paint = basePaint;
        paint._uiScale       = 1.0f;
        _output.paintTree( _tree, measuredCount, paint, textureSize );
    }

    void WidgetComponent::WorldCanvas::append( vector<CanvasTargetDrawList>& inoutListTarget ) const
    {
        CanvasTargetDrawList& target = inoutListTarget.emplace_back();
        target._targetPath           = _targetName;
        target._pList                = _output.getSharedCanvas(); // 칠할 때 대상 크기를 텍스처 크기로 정했다(`update`)
        target._clearColor           = float4{};
        target._contentRevision      = _output.getRevision();
    }

    void WidgetComponent::WorldCanvas::createQuad( GameObject& owner, GameObjectManager& manager, const float2& textureSize, const float3& scale )
    {
        if ( _quad.isValid() )
            return;
        // 스프라이트 사각형(양면, 단위 크기)에 렌더 텍스처를 읽는 머티리얼 인스턴스를 붙인다. 캔버스는 프리멀티플라이로 그리므로 셰이더가 직선 알파로 되돌린다.
        StringBuilder<constant::buffer::kMax256> quadName;
        quadName.appendFormat( "%#_WidgetQuad", owner.getName().c_str() );
        GameObject*    pQuad = manager.createGameObject( hashed_string( quadName.c_str() ) );
        MeshComponent* pMesh = pQuad != nullptr ? pQuad->addComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return;
        pQuad->setTransient( true );           // 세운 쪽이 다시 세우는 파생 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
        (void)pQuad->attachToParent( &owner ); // 방금 만든 같은 씬의 사각형이라 거부될 이유가 없다(틱 중이면 미뤄진다)
        // 렌더 텍스처 크기는 처음 만드는 쪽이 정한다. 머티리얼 인스턴스(렌더 스레드)가 캔버스보다 먼저 빌려도 위젯 크기로 만들어지도록 먼저 알린다.
        AssetManager* pAssetManager = manager.getSceneEngineSubsystems()._pAssetManager;
        if ( pAssetManager != nullptr )
        {
            pAssetManager->getAssetCache<TextureCache>().getRenderTargetDeclarationSink().declareRenderTarget( _targetName.view(), static_cast<uint32>( textureSize._x ),
                                                                                                               static_cast<uint32>( textureSize._y ), RenderTargetColorSpace::DisplaySignal );
        }
        pMesh->setMeshID( MeshAssetFormat::kBuiltinSprite );
        pMesh->setMaterialPath( SpriteRenderUtil::getSpriteMaterialPath().c_str() );
        pMesh->setLocalScale( scale );
        if ( pMesh->getMaterial() != nullptr )
        {
            shared_ptr<MaterialInstance> instance = MaterialInstance::create( pMesh->getMaterial() );
            instance->setTextureParameter( kMaterialStandardProperties._albedoMap.makeName(), _targetName.view() );
            (void)instance->setParameter( hashed_string( "_premultipliedTexture" ), "1" ); // 셰이더 값 칸이다(키워드 아님) — sprite_2d.material 이 선언한다
            pMesh->setMaterialInstance( std::move( instance ) );
        }
        _quad = pQuad->getHandle();
    }

    void WidgetComponent::WorldCanvas::destroyQuad( GameObjectManager* pManager )
    {
        if ( _quad.isValid() == false )
            return;
        if ( pManager != nullptr )
            pManager->destroyGameObject( _quad ); // 이미 사라진 사각형이면 할 일이 없다
        _quad = GameObjectHandle{};
    }

    void WidgetComponent::WorldCanvas::applyQuadScale( GameObjectManager* pManager, const float3& scale )
    {
        GameObject*    pQuad = pManager != nullptr && _quad.isValid() ? pManager->resolveGameObject( _quad ) : nullptr;
        MeshComponent* pMesh = pQuad != nullptr ? pQuad->getComponent<MeshComponent>() : nullptr;
        if ( pMesh != nullptr )
            pMesh->setLocalScale( scale );
    }

    WidgetComponent::WidgetComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _pendingContent{}
        , _pWidgetSubsystem{ nullptr }
        , _marker{}
        , _pWorldCanvas{}
        , _bHidden{ SW_FALSE }
        , _bClampToScreenEdge{ SW_FALSE }
        , _bScaleWithDistance{ SW_FALSE }
        , _bAcceptsInput{ SW_FALSE }
        , _bOccludedByPhysics{ SW_FALSE }
    {
    }

    WidgetComponent::~WidgetComponent()
    {
        linkWidgetSubsystem( nullptr );
    }

    void WidgetComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        // 마커와 월드 사각형은 주 씬 컴포넌트의 월드 점을 따른다 — 위젯 자신이 씬 컴포넌트라(언리얼 `UWidgetComponent`) 오브젝트에 늘 주 씬 컴포넌트가 있다.
        UIWidgetComponentSubsystem* pService = WidgetComponentInternal::findWidgetSubsystem( *this );
        if ( pService != nullptr && getContent() == nullptr )
            createDocumentContent( *pService );
        linkWidgetSubsystem( pService );
        GameObjectManager* pManager = pService != nullptr && _space == WidgetSpace::World ? findMutableManager() : nullptr;
        if ( pManager != nullptr )
            getOrCreateWorldCanvas().createQuad( getOwner(), *pManager, getWorldTextureSize(), getWorldQuadScale() );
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
        if ( _pWorldCanvas != nullptr )
            _pWorldCanvas->destroyQuad( findMutableManager() );
        linkWidgetSubsystem( nullptr );
        SceneComponent::onEndPlay();
    }

    void WidgetComponent::linkWidgetSubsystem( UIWidgetComponentSubsystem* pService )
    {
        if ( _pWidgetSubsystem == pService )
            return;
        if ( _pWidgetSubsystem != nullptr )
        {
            detachContent();
            _pWidgetSubsystem->unregisterComponent( *this );
        }
        _pWidgetSubsystem = pService;
        if ( _pWidgetSubsystem == nullptr )
            return;
        _pWidgetSubsystem->registerComponent( *this );
        attachContent();
    }

    void WidgetComponent::onWidgetSubsystemRemoved()
    {
        _pWidgetSubsystem = nullptr;
        _marker           = ScreenMarker{}; // 표가 서비스와 함께 사라진다
    }

    void WidgetComponent::setContent( unique_ptr<Widget> content )
    {
        detachContent();
        _pendingContent = std::move( content );
        attachContent();
    }

    Widget* WidgetComponent::getContent() const
    {
        if ( _pendingContent != nullptr )
            return _pendingContent.get();
        Widget* pWorldContent = _pWorldCanvas != nullptr ? _pWorldCanvas->getContent() : nullptr;
        return pWorldContent != nullptr ? pWorldContent : _marker.findWidget();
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

    WidgetComponent::WorldCanvas& WidgetComponent::getOrCreateWorldCanvas()
    {
        if ( _pWorldCanvas == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> targetPath;
            targetPath.appendFormat( "rendertarget/widget_%#", getComponentID() );
            _pWorldCanvas = make_unique<WorldCanvas>( targetPath.view() );
        }
        return *_pWorldCanvas;
    }

    bool WidgetComponent::hasWorldContent() const
    {
        return _space == WidgetSpace::World && _pWorldCanvas != nullptr && _pWorldCanvas->getContent() != nullptr;
    }

    void WidgetComponent::attachContent()
    {
        if ( _pWidgetSubsystem == nullptr || _pendingContent == nullptr )
            return;
        if ( _space == WidgetSpace::World )
            getOrCreateWorldCanvas().setContent( std::move( _pendingContent ) );
        else if ( _marker.isAttached() == false )
            _marker.attach( _pWidgetSubsystem->getMarkers(), std::move( _pendingContent ) );
    }

    void WidgetComponent::detachContent()
    {
        if ( _pWorldCanvas != nullptr )
            _pWorldCanvas->setContent( nullptr );
        _marker.detach();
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

    CanvasMarkerRecord WidgetComponent::makeGPUMarkerRecord( const SceneComponent& scene ) const
    {
        CanvasMarkerRecord record{};
        record._worldPosition     = scene.getWorldPosition() + _worldOffset;
        record._maxDistance       = _maxDistance;
        record._screenOffset      = _screenOffset;
        record._referenceDistance = _bScaleWithDistance ? _referenceDistance : 0.0f;
        record._flags             = _bClampToScreenEdge ? static_cast<uint32>( CanvasMarkerFlag::Clamp ) : 0u;
        record._worldOffset       = _worldOffset;
        // GPU 가 변환을 가진 메시(주 씬 컴포넌트가 곧 메시)면 프리미티브 번호를 실어 렌더러가 GPUScene 인스턴스 변환을 읽게 한다 — GPU 가 옮기는 인스턴스(회전 시드 · 입자)의 위치는 게임 스레드가 모른다.
        // 월드 점은 그대로 싣는다: 인스턴스 칸이 아직 없는 프레임(로드 중 · 걸러짐 · 반투명)은 이 점을 쓴다.
        const MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr && static_cast<const SceneComponent*>( pMesh ) == &scene )
            record._primitiveIndex = pMesh->getPrimitiveIndex();
        return record;
    }

    WidgetMarkerPlacement WidgetComponent::computeMarkerPlacement( const float4x4& viewProjection, const float3& cameraPosition, const float3& worldPosition,
                                                                   const float2& viewportSize ) const
    {
        using Internal = WidgetComponentInternal;
        using Math     = shadermath::CanvasMarkerMath; // canvas_marker.hlsl 과 같은 식(canvas_quad.hlsli)
        WidgetMarkerPlacement placement{};
        placement._distance = float3::getDistance( cameraPosition, worldPosition );
        if ( Math::isTooFar( placement._distance, _maxDistance ) )
        {
            placement._bVisible = SW_FALSE;
            return placement;
        }
        placement._scale = Math::computeDistanceScale( placement._distance, _bScaleWithDistance ? _referenceDistance : 0.0f, Internal::kMinDistanceScale,
                                                       Internal::kMaxDistanceScale );

        const float4                         clip   = float4::transform( float4{ worldPosition._x, worldPosition._y, worldPosition._z, 1.0f }, viewProjection );
        const shadermath::CanvasMarkerScreen screen = Math::placeOnScreen( clip._x, clip._y, clip._w, viewportSize._x, viewportSize._y, _screenOffset._x, _screenOffset._y,
                                                                           Internal::kEdgeMargin, Internal::kMinClipW, _bClampToScreenEdge == SW_TRUE );
        if ( screen._bVisible == 0 )
        {
            placement._bVisible = SW_FALSE;
            return placement;
        }
        placement._position = float2{ screen._x, screen._y };
        if ( screen._bClamped != 0 )
        {
            placement._bClamped = SW_TRUE;
            // UI 는 y 아래가 +이므로 위(0, -1)가 0 도, 오른쪽(1, 0)이 90 도다.
            placement._edgeAngle = MathUtil::atan2( screen._directionX, -screen._directionY );
        }
        return placement;
    }

    void WidgetComponent::makeGPUMarkerView( const MarkerView& view, const float2& viewportSize, CanvasMarkerView& outView )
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

    void WidgetComponent::updateScreenMarker( const UIViewport& viewport, MarkerView& inoutView )
    {
        if ( _marker.isAttached() == false || viewport._physicalSize._y <= 0.0f )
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
            if ( bMarkerHidden )
                _marker.hideOnGPU();
            else
                _marker.placeOnGPU( makeGPUMarkerRecord( *pScene ), _drawSize, _pivot );
            return;
        }
        _marker.releaseGPU(); // GPU 에서 CPU 투영으로 돌아왔다(설정을 껐거나 다른 관리자 · 기능이 붙었다)
        if ( bMarkerHidden )
        {
            _marker.hide( inoutView._pMarkerScreen );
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
        if ( placement._bVisible == SW_FALSE )
        {
            _marker.hide( inoutView._pMarkerScreen );
            return;
        }
        Widget* pWidget = _marker.place( inoutView._pMarkerScreen, placement, _drawSize, _pivot );
        if ( pWidget != nullptr )
            onMarkerPlaced( *pWidget, placement );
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
        if ( hasWorldContent() )
            _pWorldCanvas->update( baseLayout, basePaint, getWorldTextureSize() );
    }

    void WidgetComponent::appendWorldCanvas( vector<CanvasTargetDrawList>& inoutListTarget ) const
    {
        if ( hasWorldContent() )
            _pWorldCanvas->append( inoutListTarget );
    }

    bool WidgetComponent::tryComputeWorldQuadMatrix( float4x4& outMatrix ) const
    {
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return false;
        // 사각형 오브젝트는 오너의 자식이고 로컬 스케일만 `_worldSize` 다(`WorldCanvas::createQuad`) — 행벡터 규약이라 로컬 × 부모 순서다.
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
        PhysicsQueryFilter filter{ PhysicsLayerMask::makeAll() }; // 앞에 선 캐릭터도 화면을 가린다
        filter._ignoreUserData = owner.getObjectID();
        PhysicsCastHit3D hit{};
        if ( pPhysics->raycast( origin, direction, distance, filter, hit ) == false )
            return false;
        return hit._distance < distance - WidgetComponentInternal::kOcclusionTolerance;
    }

    bool WidgetComponent::pickWorld( const Ray& ray, bool bRequireInside, WorldWidgetHit& outHit ) const
    {
        float4x4 quadWorld{};
        if ( canAcceptWorldInput() == false || tryComputeWorldQuadMatrix( quadWorld ) == false )
            return false;
        if ( WorldWidgetHit::intersectQuad( quadWorld, ray, getWorldTextureSize(), bRequireInside, outHit ) == false )
            return false;
        return _bOccludedByPhysics == false || isRayBlockedByPhysics( ray._origin, ray._direction, outHit._distance ) == false;
    }

    UIPointerResult WidgetComponent::dispatchWorldPointer( const UIPointerEvent& event )
    {
        if ( canAcceptWorldInput() == false )
            return UIPointerResult{};
        return _pWorldCanvas->dispatchPointer( event );
    }

    void WidgetComponent::clearWorldHover()
    {
        if ( _pWorldCanvas != nullptr )
            _pWorldCanvas->getPointer().clearHover();
    }

    bool WidgetComponent::isWorldPointerCaptured() const
    {
        return hasWorldContent() && _pWorldCanvas->getPointer().getCaptureTree() != nullptr;
    }

    void WidgetComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( WidgetComponent, _worldSize ) && _pWorldCanvas != nullptr )
            _pWorldCanvas->applyQuadScale( findMutableManager(), getWorldQuadScale() );
    }
} // namespace sw
