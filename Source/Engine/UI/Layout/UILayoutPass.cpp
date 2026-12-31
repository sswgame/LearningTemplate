#include "pch.h"

#include "Engine/UI/Layout/UILayoutPass.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    namespace
    {
        struct UILayoutPassInternal
        {
            static constexpr WidgetDirty kLayoutBits = WidgetDirty::Layout | WidgetDirty::ChildLayout;
            static constexpr WidgetDirty kClearBits  = WidgetDirty::Layout | WidgetDirty::ChildLayout | WidgetDirty::Arrange | WidgetDirty::LayoutRoot;

            /** @brief 한 축에 슬롯을 적용해 크기와 앞쪽 띄움을 정합니다. */
            static void applySlotAxis( UIAlignment alignment, float32 overrideLength, float32 maxLength, float32 desired, float32 inner, float32& outOffset,
                                       float32& outLength )
            {
                const bool bFixed = overrideLength > 0.0f;
                float32    length = ( alignment == UIAlignment::Fill && bFixed == false ) ? inner : MathUtil::min( desired, inner );
                if ( bFixed )
                    length = MathUtil::min( overrideLength, inner );
                if ( maxLength > 0.0f )
                    length = MathUtil::min( length, maxLength );
                const UIAlignment placeAlignment = alignment == UIAlignment::Fill ? UIAlignment::Start : alignment;
                outOffset                        = UILayoutPassInternal::computeAlignmentOffset( placeAlignment, inner - length );
                outLength                        = length;
            }

            /** @brief 오른쪽에서 왼쪽 부모가 읽는 슬롯입니다. 여백은 왼쪽과 오른쪽을, 가로 정렬은 Start 와 End 를 맞바꿉니다(위치 거울 처리는 `PanelWidget::arrangeChild` 가 합니다). */
            static WidgetLayoutSlot makeMirroredSlot( const WidgetLayoutSlot& slot )
            {
                WidgetLayoutSlot mirrored = slot;
                mirrored._padding._x      = slot._padding._z;
                mirrored._padding._z      = slot._padding._x;
                if ( slot._horizontalAlignment == UIAlignment::Start )
                    mirrored._horizontalAlignment = UIAlignment::End;
                else if ( slot._horizontalAlignment == UIAlignment::End )
                    mirrored._horizontalAlignment = UIAlignment::Start;
                return mirrored;
            }

            /** @brief 물리 픽셀에 맞춘 변 두 개로 한 축을 보정합니다(@p origin 은 부모 로컬 원점의 화면 좌표). */
            static void snapAxis( float32 origin, float32 uiScale, float32& inoutPosition, float32& inoutLength )
            {
                const float32 begin = MathUtil::roundToFraction( origin + inoutPosition, uiScale );
                const float32 end   = MathUtil::roundToFraction( origin + inoutPosition + inoutLength, uiScale );
                inoutPosition       = begin - origin;
                inoutLength         = MathUtil::max( 0.0f, end - begin );
            }

            /** @brief 부모 기하 안 로컬 사각형의 기하를 만듭니다(렌더 변환 적용 전). */
            static WidgetGeometry composeGeometry( const WidgetGeometry& parent, const float2& localPosition, const float2& size )
            {
                WidgetGeometry placed{};
                placed._position    = float2{ parent._position._x + localPosition._x, parent._position._y + localPosition._y };
                placed._size        = size;
                placed._axisX       = parent._axisX;
                placed._axisY       = parent._axisY;
                placed._translation = parent.transformPoint( localPosition );
                return placed;
            }

            /**
             * @brief 슬롯 사각형 안에서 위젯 사각형을 정합니다(여백, 정렬, 정해진 크기, 최대).
             * @param fixedSize 위젯의 정해진 크기입니다(`Widget::computeFixedSize`, 0 인 축은 정해지지 않음).
             * @param desired 위젯의 원하는 크기입니다(measure 결과). Fill 정렬이면 쓰지 않습니다.
             */
            static void applySlot( const WidgetLayoutSlot& slot, const float2& fixedSize, const float2& desired, const float2& slotPosition, const float2& slotSize, float2& outPosition, float2& outSize )
            {
                const float2  padding     = UILayoutPass::getPaddingSize( slot._padding );
                const float32 innerWidth  = MathUtil::max( 0.0f, slotSize._x - padding._x );
                const float32 innerHeight = MathUtil::max( 0.0f, slotSize._y - padding._y );
                float32       offsetX     = 0.0f;
                float32       offsetY     = 0.0f;
                UILayoutPassInternal::applySlotAxis( slot._horizontalAlignment, fixedSize._x, slot._maxSize._x, desired._x, innerWidth, offsetX, outSize._x );
                UILayoutPassInternal::applySlotAxis( slot._verticalAlignment, fixedSize._y, slot._maxSize._y, desired._y, innerHeight, offsetY, outSize._y );
                outPosition._x = slotPosition._x + slot._padding._x + offsetX;
                outPosition._y = slotPosition._y + slot._padding._y + offsetY;
            }

            /** @brief 정렬이 남은 공간 @p freeSpace 에서 앞쪽으로 띄우는 길이입니다(Fill 과 Start 는 0, Center 는 절반, End 는 전부). */
            static float32 computeAlignmentOffset( UIAlignment alignment, float32 freeSpace )
            {
                switch ( alignment )
                {
                    case UIAlignment::Fill:
                    case UIAlignment::Start:
                        return 0.0f;
                    case UIAlignment::Center:
                        return freeSpace * 0.5f;
                    case UIAlignment::End:
                        return freeSpace;
                }
                return 0.0f;
            }
        };
    } // namespace

    uint32 UILayoutPass::update( WidgetTree& tree, const UILayoutContext& context )
    {
        WidgetTree::LayoutState& state = tree._layout;
        ++state._serial;
        if ( state._serial == 0 )
            state._serial = 1;
        const uint32 measureCountBefore = state._measureCount;

        const bool bScaleChanged = state._uiScale != context._uiScale || state._textScale != context._textScale;
        if ( bScaleChanged )
        {
            invalidateAllLayout( tree );
            state._uiScale   = context._uiScale;
            state._textScale = context._textScale;
        }

        // 텍스트 버전(언어) · 늦게 온 글꼴 · 액션 글리프가 바뀌었으면 이 트리의 위젯에 알린다. 트리가 지난 번호를 들어 화면 스택 · 스택 밖 화면 · World 위젯이 같은 길이다
        // (스택만 훑으면 World 위젯의 글이 옛 언어로 남는다).
        const bool bTextChanged  = state._textRevision != context._textRevision || state._fontRevision != context._fontRevision;
        const bool bGlyphChanged = state._glyphRevision != context._glyphRevision;
        if ( bTextChanged || bGlyphChanged )
        {
            state._textRevision  = context._textRevision;
            state._fontRevision  = context._fontRevision;
            state._glyphRevision = context._glyphRevision;
            vector<Widget*> listWidget;
            tree.collectWidgetsInDocumentOrder( listWidget );
            for ( Widget* pWidget : listWidget )
            {
                if ( bTextChanged )
                    pWidget->onTextRevisionChanged();
                if ( bGlyphChanged )
                    pWidget->onInputGlyphsChanged();
            }
        }

        Widget* const pRoot = tree.getRoot();
        if ( pRoot == nullptr )
        {
            state._listDirtyRoot.clear();
            return 0;
        }
        // 문화권 방향이 바뀌어 루트의 방향이 달라지면 트리 전체를 다시 배치한다(크기는 그대로이며 measure 는 캐시를 쓴다).
        if ( pRoot->_layoutSerial != 0 && pRoot->_resolvedFlowDirection != pRoot->getFlowDirection().value_or( context._cultureDirection ) )
            pRoot->_dirtyFlags |= WidgetDirty::Arrange;

        // 루트 목록을 먼저 떼어 둔다. 순회하는 동안에는 arrange 의 기하 변경으로 그리기 더티만 생긴다. 목록 순서대로 처리하고, 이미 위에서 다시 측정한 루트는
        // 비트가 지워져 건너뛴다. 처리 순서와 상관없이 마지막에 배치한 쪽이 맞다. 조상이 나중이면 조상이 다시 배치한다.
        // 지역 벡터와 바꾸면 더티가 생긴 프레임마다 두 목록의 용량을 버리고 다시 잡는다 — 트리가 든 버퍼와 맞바꿔 용량을 지킨다.
        vector<WidgetID>& listRoot = state._listPassScratch;
        listRoot.clear();
        listRoot.swap( state._listDirtyRoot );

        const bool bInsetsChanged = state._safeInsets != context._safeInsets;
        state._safeInsets         = context._safeInsets;
        const bool bRootPending   = bInsetsChanged || pRoot->_layoutSerial == 0 || pRoot->_lastSlotSize != context._viewportSize ||
                                    EnumUtil::hasAnyFlag( pRoot->_dirtyFlags, UILayoutPassInternal::kClearBits );
        if ( bRootPending )
            layoutTreeRoot( *pRoot, context );

        for ( const WidgetID& id : listRoot )
        {
            Widget* const pWidget        = tree.findWidgetByID( id );
            const bool    bNotLayoutRoot = pWidget == nullptr || pWidget == pRoot || EnumUtil::hasAnyFlag( pWidget->_dirtyFlags, WidgetDirty::LayoutRoot ) == false;
            if ( bNotLayoutRoot )
                continue;
            if ( pWidget->_layoutSerial == 0 || pWidget->getParent() == nullptr )
                continue; // 아직 배치된 적이 없다. 조상의 순회가 처음 측정한다
            measure( *pWidget, context, pWidget->_lastAvailableSize );
            arrange( *pWidget, context, pWidget->getParent()->getGeometry(), pWidget->_lastSlotPosition, pWidget->_lastSlotSize );
            clearLayoutFlags( *pWidget );
        }
        return state._measureCount - measureCountBefore;
    }

    float2 UILayoutPass::measure( Widget& widget, const UILayoutContext& context, const float2& availableSize )
    {
        if ( widget.getVisibility() == WidgetVisibility::Collapsed )
            return float2{};

        const WidgetLayoutSlot& slot      = widget.getLayoutSlot();
        const float2            fixedSize = widget.computeFixedSize();
        float2                  inner     = availableSize;
        if ( fixedSize._x > 0.0f )
            inner._x = fixedSize._x;
        else if ( slot._maxSize._x > 0.0f )
            inner._x = MathUtil::min( inner._x, slot._maxSize._x );
        if ( fixedSize._y > 0.0f )
            inner._y = fixedSize._y;
        else if ( slot._maxSize._y > 0.0f )
            inner._y = MathUtil::min( inner._y, slot._maxSize._y );

        const bool bCached = isMeasureStale( widget ) == false && widget._lastAvailableSize == inner;
        if ( bCached )
            return widget._desiredSize;

        float2            desired = widget.computeDesiredSize( context, inner );
        WidgetTree* const pTree   = widget.getTree(); // 순회 번호 · 측정 수는 트리가 든다 — 떨어진 위젯은 캐시하지 않는다(번호 0)
        if ( pTree != nullptr )
            ++pTree->_layout._measureCount;
        if ( fixedSize._x > 0.0f )
            desired._x = fixedSize._x;
        if ( fixedSize._y > 0.0f )
            desired._y = fixedSize._y;
        desired._x = MathUtil::max( desired._x, slot._minSize._x );
        desired._y = MathUtil::max( desired._y, slot._minSize._y );
        if ( slot._maxSize._x > 0.0f )
            desired._x = MathUtil::min( desired._x, slot._maxSize._x );
        if ( slot._maxSize._y > 0.0f )
            desired._y = MathUtil::min( desired._y, slot._maxSize._y );

        widget._desiredSize       = desired;
        widget._lastAvailableSize = inner;
        widget._layoutSerial      = pTree != nullptr ? pTree->_layout._serial : 0;
        return desired;
    }

    void UILayoutPass::arrange( Widget& widget, const UILayoutContext& context, const WidgetGeometry& parentGeometry, const float2& slotPosition,
                                const float2& slotSize )
    {
        if ( widget.getVisibility() == WidgetVisibility::Collapsed )
            return;
        // 이번 순회에서 측정하지 않은 더티 위젯(배치만 다시 하는 조상 아래의 경계)은 배치하기 전에 지난 가용 크기로 다시 측정한다.
        if ( isMeasureStale( widget ) )
            measure( widget, context, widget._layoutSerial == 0 ? slotSize : widget._lastAvailableSize );

        widget._lastSlotPosition = slotPosition;
        widget._lastSlotSize     = slotSize;

        // 흐름 방향: 자기 슬롯(여백과 정렬)은 부모의 방향으로 읽고, 자기 방향은 자식을 배치할 때 쓴다.
        const PanelWidget* const pParent         = widget.getParent();
        const TextDirection      parentDirection = pParent != nullptr ? pParent->getResolvedFlowDirection() : context._cultureDirection;
        const TextDirection      direction       = widget.getFlowDirection().value_or( parentDirection );
        if ( widget._resolvedFlowDirection != direction )
        {
            widget._resolvedFlowDirection = direction;
            widget.invalidate( WidgetDirty::Paint ); // 기하가 그대로여도 그리기가 방향을 따른다(텍스트 문단 방향, 거울 이미지)
        }

        float2 position{};
        float2 size{};
        if ( parentDirection == TextDirection::RightToLeft )
            UILayoutPassInternal::applySlot( UILayoutPassInternal::makeMirroredSlot( widget.getLayoutSlot() ), widget.computeFixedSize(), widget.getDesiredSize(), slotPosition, slotSize, position, size );
        else
            UILayoutPassInternal::applySlot( widget.getLayoutSlot(), widget.computeFixedSize(), widget.getDesiredSize(), slotPosition, slotSize, position, size );
        if ( parentGeometry.isAxisAligned() && context._uiScale > 0.0f )
        {
            UILayoutPassInternal::snapAxis( parentGeometry._translation._x, context._uiScale, position._x, size._x );
            UILayoutPassInternal::snapAxis( parentGeometry._translation._y, context._uiScale, position._y, size._y );
        }

        const WidgetGeometry placed = UILayoutPassInternal::composeGeometry( parentGeometry, position, size );
        widget.setArrangedGeometry( widget.getRenderTransform().applyTo( placed ) );

        PanelWidget* const pPanel = widget.asPanel();
        if ( pPanel != nullptr )
            pPanel->arrangeChildren( context, size );
    }

    void UILayoutPass::invalidateAllLayout( WidgetTree& tree )
    {
        for ( const auto& [id, pWidget] : tree._mapIDToWidget )
        {
            pWidget->_dirtyFlags |= UILayoutPassInternal::kLayoutBits;
        }
        if ( tree.getRoot() != nullptr )
            tree.addLayoutRoot( *tree.getRoot() );
    }

    TextDirection UILayoutPass::getCultureDirection( const LocalizationSubsystem* pLocalization )
    {
        const LocalizationSubsystem* pCulture = pLocalization != nullptr ? pLocalization : engine::EngineScopeUtil::findSubsystem<LocalizationSubsystem>();
        return pCulture != nullptr ? pCulture->getTextDirection() : TextDirection::LeftToRight;
    }

    bool UILayoutPass::isMeasureStale( const Widget& widget )
    {
        const WidgetTree* const pTree = widget.getTree();
        return widget._layoutSerial == 0 || pTree == nullptr || ( EnumUtil::hasAnyFlag( widget._dirtyFlags, UILayoutPassInternal::kLayoutBits ) && widget._layoutSerial != pTree->_layout._serial );
    }

    void UILayoutPass::clearLayoutFlags( Widget& widget )
    {
        if ( widget.getVisibility() == WidgetVisibility::Collapsed )
        {
            // 접힌 위젯은 측정하지 않았다. 자기 Layout 은 지우고(다시 보이게 될 때 위로 번지게 한다) ChildLayout 을 남겨 그때 그 아래를 다시 측정하게 한다.
            // 접힌 동안 자손이 바뀌면 번짐이 여기서 멈춘다(이미 ChildLayout 이기 때문이다).
            if ( EnumUtil::hasAnyFlag( widget._dirtyFlags, UILayoutPassInternal::kClearBits ) )
                widget._dirtyFlags = ( widget._dirtyFlags & ~UILayoutPassInternal::kClearBits ) | WidgetDirty::ChildLayout;
            return;
        }
        if ( EnumUtil::hasAnyFlag( widget._dirtyFlags, UILayoutPassInternal::kClearBits ) == false )
            return;
        widget._dirtyFlags &= ~UILayoutPassInternal::kClearBits;
        for ( const unique_ptr<Widget>& child : widget.getChildren() )
        {
            clearLayoutFlags( *child );
        }
    }

    void UILayoutPass::layoutTreeRoot( Widget& root, const UILayoutContext& context )
    {
        const WidgetGeometry viewport = WidgetGeometry::makeAxisAligned( float2{}, context._viewportSize );
        measure( root, context, context._viewportSize );
        arrange( root, context, viewport, float2{}, context._viewportSize );
        clearLayoutFlags( root );
    }

    float2 UILayoutPass::measureOverlayChildren( const PanelWidget& panel, const UILayoutContext& context, const float2& availableSize )
    {
        float2 desiredMax{};
        for ( uint32 index = 0; index < panel.getChildCount(); ++index )
        {
            Widget& child = *panel.getChild( index );
            if ( child.getVisibility() == WidgetVisibility::Collapsed )
                continue;
            const float2 padding = getPaddingSize( child.getLayoutSlot()._padding );
            const float2 desired = measure( child, context, float2{ computeRemaining( availableSize._x, padding._x ), computeRemaining( availableSize._y, padding._y ) } );
            desiredMax._x        = MathUtil::max( desiredMax._x, desired._x + padding._x );
            desiredMax._y        = MathUtil::max( desiredMax._y, desired._y + padding._y );
        }
        return desiredMax;
    }

    float32 UILayoutPass::computeRemaining( float32 available, float32 used )
    {
        if ( isUnbounded( available ) )
            return kUIUnbounded;
        return MathUtil::max( 0.0f, available - used );
    }
} // namespace sw
