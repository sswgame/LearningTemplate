#include "pch.h"

#include "Engine/UI/Widget/TextWidget.h"

#include "Core/Math/Color.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/TextItemizer.h"
#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/Input/UIActionGlyphSource.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Layout/UIScaleSettings.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Style/WidgetStyle.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct TextWidgetInternal
        {
            /** @brief 리치 텍스트 색(0xRRGGBBAA)을 곧은 RGBA 로 바꿉니다. 알파는 위젯 색의 알파를 곱한다. */
            static float4 unpackColor( uint32 rgba, float32 alpha ) { return Color::fromRGBA( rgba ).scaleAlpha( alpha ).toFloat4(); }

            /** @brief 리치 텍스트 색이 없음(위젯 색 그대로)을 뜻하는 값입니다(`LaidOutGlyph::_colorRGBA`). */
            static constexpr uint32 kWidgetColor = 0xFFFFFFFFu;

            /** @brief 글이 아이콘 글자(사용자 정의 영역)로만 이루어졌으면 true 입니다. 빈 글은 false 입니다. */
            static bool isIconOnly( string_view text )
            {
                size_t offset = 0;
                while ( offset < text.size() )
                {
                    if ( TextItemizer::isPrivateUse( StringUtil::decodeUTF8( text, offset ) ) == false )
                        return false;
                }
                return text.empty() == false;
            }

            /** @brief 색 · 외곽선은 그리기만, 글 칸은 배치까지 바뀝니다. 글 칸은 이유 대신 `invalidateText`(표시 글 · 배치 캐시까지 비운다)를 부릅니다. */
            static constexpr WidgetDirty kPaintDirty = WidgetDirty::Paint;
            static constexpr WidgetDirty kTextDirty  = WidgetDirty::Layout | WidgetDirty::Paint;
        };
    } // namespace

    struct TextWidget::BoundProperty
    {
        static constexpr WidgetPropertyDirty kArrPaintRow[] = {
            {SW_PROPERTY_NAME_TEXT( TextWidget,        _color ), TextWidgetInternal::kPaintDirty},
            {SW_PROPERTY_NAME_TEXT( TextWidget, _outlineColor ), TextWidgetInternal::kPaintDirty},
            {SW_PROPERTY_NAME_TEXT( TextWidget, _outlineWidth ), TextWidgetInternal::kPaintDirty}
        };
        static constexpr WidgetPropertyDirty kArrTextRow[] = {
            {SW_PROPERTY_NAME_TEXT( TextWidget,       _text ), TextWidgetInternal::kTextDirty},
            {SW_PROPERTY_NAME_TEXT( TextWidget,      _style ), TextWidgetInternal::kTextDirty},
            {SW_PROPERTY_NAME_TEXT( TextWidget,  _bRichText ), TextWidgetInternal::kTextDirty},
            {SW_PROPERTY_NAME_TEXT( TextWidget, _bLocalized ), TextWidgetInternal::kTextDirty}
        };
    };

    TextWidget::TextWidget()
        : Widget{}
        , _displayText{}
        , _displayRevision{ 0 }
        , _richText{}
        , _layoutCache{}
        , _layoutWidth{ 0.0f }
        , _layoutFontSize{ 0.0f }
        , _pLayoutStyle{ nullptr }
        , _bLayoutValid{ SW_FALSE }
        , _bLayoutRTL{ SW_FALSE }
        , _bRichText{ SW_FALSE }
        , _bLocalized{ SW_TRUE }
        , _bDisplayValid{ SW_FALSE }
        , _bHasActionTag{ SW_FALSE }
        , _bRichParsed{ SW_FALSE }
    {
    }

    TextWidget::~TextWidget() = default;

    const PropertyName& TextWidget::getTextPropertyName()
    {
        return SW_PROPERTY_NAME( TextWidget, _text );
    }

    void TextWidget::setText( string_view text )
    {
        if ( _text == text )
            return;
        _text = string{ text };
        invalidateText();
    }

    void TextWidget::setTextStyle( const TextLayoutStyle& style )
    {
        _style = style;
        invalidateText();
    }

    void TextWidget::setColor( const float4& color )
    {
        if ( _color == color )
            return;
        _color = color;
        invalidate( TextWidgetInternal::kPaintDirty );
    }

    void TextWidget::setOutline( const float4& color, float32 width )
    {
        if ( _outlineColor == color && _outlineWidth == width )
            return;
        _outlineColor = color;
        _outlineWidth = width;
        invalidate( TextWidgetInternal::kPaintDirty );
    }

    void TextWidget::setRichText( bool bRichText )
    {
        if ( _bRichText == bRichText )
            return;
        _bRichText = bRichText;
        invalidateText();
    }

    void TextWidget::fillOwnStyle( UIStyleState styleStates, UIOwnStyle& outStyle ) const
    {
        Widget::fillOwnStyle( styleStates, outStyle );
        outStyle.set<UIStyleField::Font>( _style._font ); // 수치가 아니라 전환은 읽지 않는다. 겉모습(`computeEffectiveStyle`)의 글꼴 기본값이다
        outStyle.set<UIStyleField::TextColor>( _color );
        outStyle.set<UIStyleField::TextOutlineColor>( _outlineColor );
        outStyle.set<UIStyleField::TextOutlineWidth>( _outlineWidth );
        outStyle.set<UIStyleField::FontSize>( _style._fontSize );
    }

    void TextWidget::onBoundPropertyChanged( const PropertyInfo& property )
    {
        const WidgetPropertyDirty* pPaintRow = findBoundPropertyDirty( BoundProperty::kArrPaintRow, property );
        if ( pPaintRow != nullptr )
        {
            invalidate( pPaintRow->_dirtyReason );
            return;
        }
        if ( findBoundPropertyDirty( BoundProperty::kArrTextRow, property ) != nullptr )
        {
            invalidateText();
            return;
        }
        Widget::onBoundPropertyChanged( property );
    }

    void TextWidget::setLocalized( bool bLocalized )
    {
        if ( _bLocalized == bLocalized )
            return;
        _bLocalized = bLocalized;
        invalidateText();
    }

    void TextWidget::onTextRevisionChanged()
    {
        // 현지화하지 않는 글도 다시 배치한다 — 문화권이 바뀌면 대체 면 연쇄와 셰이핑 언어(`TextLayoutStyle::_language`)가 달라진다
        if ( _text.empty() == false )
            invalidateText();
    }

    void TextWidget::onInputGlyphsChanged()
    {
        if ( _bHasActionTag )
            invalidateText();
    }

    void TextWidget::resolveDisplayText( const LocalizationSubsystem* pLocalization, uint32 textRevision, const UIActionGlyphSource* pActionGlyphs ) const
    {
        if ( _bDisplayValid && _displayRevision == textRevision )
            return;
        const bool   bResolve = _bLocalized && pLocalization != nullptr && _text.empty() == false;
        const string resolved = bResolve ? LocalizedText::resolve( pLocalization, _text ) : ( _bLocalized && LocalizedMessage::isMessage( _text ) ? LocalizedText::resolve( nullptr, _text ) : _text );
        // 액션 태그는 해석된 텍스트(번역)에서 바꾼다. 번역가가 태그 위치를 옮길 수 있기 때문이다.
        string expanded;
        _bHasActionTag = false;
        if ( pActionGlyphs != nullptr && string_view( resolved ).find( "[action=" ) != string_view::npos )
        {
            const RichTextActionGlyphResolver resolver =
                SW_DELEGATE_LAMBDA( RichTextActionGlyphResolver, [pActionGlyphs]( string_view action )
            { return pActionGlyphs->findGlyph( action ); } );
            _bHasActionTag = RichTextParser::expandActionTags( resolved, resolver, expanded ) > 0;
        }
        const string_view display = _bHasActionTag ? string_view( expanded ) : string_view( resolved );
        if ( _bDisplayValid == false || _displayText != display )
        {
            _displayText  = display;
            _bLayoutValid = false;
            _bRichParsed  = false;
        }
        _displayRevision = textRevision;
        _bDisplayValid   = true;
    }

    void TextWidget::invalidateText()
    {
        _bDisplayValid = false;
        _bLayoutValid  = false;
        _bRichParsed   = false;
        invalidate( TextWidgetInternal::kTextDirty );
    }

    TextLayoutStyle TextWidget::makeLayoutStyle( const FontDesc& font, float32 fontSize, float32 textScale ) const
    {
        TextLayoutStyle style     = _style;
        style._font               = font;
        style._fontSize           = UIScaleSettings::computeScaledFontSize( fontSize, textScale );
        style._paragraphDirection = getResolvedFlowDirection();
        return style;
    }

    string_view TextWidget::getPlainText() const
    {
        if ( _bRichText == false )
            return _displayText;
        if ( _bRichParsed == false )
        {
            RichTextParseResult::parse( _displayText, _richText );
            _bRichParsed = true;
        }
        return _richText._plainText;
    }

    const vector<RichTextSpan>* TextWidget::getSpans() const
    {
        if ( _bRichText == false )
            return nullptr;
        (void)getPlainText();
        return &_richText._listSpan;
    }

    float2 TextWidget::computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const
    {
        if ( context._pTextLayout == nullptr || _text.empty() )
            return float2{};
        resolveDisplayText( context._pLocalization, context._textRevision, context._pActionGlyphs );
        // 두 축이 고정이면 `UILayoutPass::measure` 가 결과를 고정 크기로 덮어쓴다 — 버릴 글 배치(셰이핑)를 하지 않는다. 글 해석은 위에서 끝냈다.
        const float2 fixedSize = computeFixedSize();
        if ( fixedSize._x > 0.0f && fixedSize._y > 0.0f )
            return float2{};
        // 줄 바꿈이면 가용 너비 안에서 측정한다(무한이면 한 줄). 줄 바꿈이 아니면 늘 한 줄이다.
        const bool             bBounded = UILayoutPass::isUnbounded( availableSize._x ) == false && availableSize._x > 0.0f;
        const float32          maxWidth = _style._bWrap && bBounded ? availableSize._x : 0.0f;
        const UIComputedStyle* pStyle   = getComputedStyle();
        const TextLayoutStyle  style    = makeLayoutStyle( UIComputedStyle::pick<UIStyleField::Font>( pStyle, _style._font ), UIComputedStyle::pick<UIStyleField::FontSize>( pStyle, _style._fontSize ),
                                                           context._textScale );
        return context._pTextLayout->measure( getPlainText(), style, maxWidth, getSpans() );
    }

    bool TextWidget::prepareTextLayout( const UIPaintContext& context, UITextLayoutRequest& outRequest ) const
    {
        const bool bNothingToPaintText = context._pTextLayout == nullptr || context._pGlyphCache == nullptr || _text.empty();
        if ( bNothingToPaintText )
            return false;
        resolveDisplayText( context._pLocalization, context._textRevision, context._pActionGlyphs );
        const UIComputedStyle* pStyle       = getComputedStyle();
        const TextLayoutStyle  style        = makeLayoutStyle( UIComputedStyle::pick<UIStyleField::Font>( pStyle, _style._font ), UIComputedStyle::pick<UIStyleField::FontSize>( pStyle, _style._fontSize ),
                                                               context._textScale );
        const float32          width        = getGeometry()._size._x;
        const bool             bRTL         = style._paragraphDirection == TextDirection::RightToLeft;
        const bool             bLayoutStale = _bLayoutValid == false || _layoutWidth != width || _layoutFontSize != style._fontSize || _bLayoutRTL != bRTL || _pLayoutStyle != pStyle;
        if ( bLayoutStale == false )
            return false;
        // 픽셀 맞춤(UILayoutPass)은 양 끝을 반올림해 원하는 너비에 놓인 텍스트를 물리 픽셀 하나까지 줄인다. 그만큼은 넘쳐도 한 줄로 둔다
        // (상자 줄의 버튼 텍스트가 끝 글자를 다음 줄로 넘기지 않게 하기 위해서다).
        outRequest._text      = getPlainText();
        outRequest._style     = style;
        outRequest._maxWidth  = width + computeSnapSlack( width, context._uiScale );
        outRequest._pListSpan = getSpans();
        outRequest._chain     = context._pTextLayout->openFaces( style, outRequest._pListSpan ); // 면 열기는 글꼴 서비스를 고친다 — 나눠 도는 `run` 앞, 모으는 쪽에서 끝낸다
        outRequest._pOutput   = &_layoutCache;
        _layoutWidth          = width;
        _layoutFontSize       = style._fontSize;
        _bLayoutRTL           = bRTL;
        _pLayoutStyle         = pStyle;
        _bLayoutValid         = true;
        return true;
    }

    void TextWidget::prepareGlyphs( const UIPaintContext& context ) const
    {
        const bool bNothingToPaintText = context._pTextLayout == nullptr || context._pGlyphCache == nullptr || _text.empty();
        if ( bNothingToPaintText )
            return;
        for ( const LaidOutGlyph& glyph : _layoutCache._listGlyph )
        {
            (void)context._pGlyphCache->getOrCreateGlyph( glyph._face, glyph._glyphIndex, context._frameIndex );
        }
    }

    void TextWidget::paint( CanvasPainter& painter, const UIPaintContext& context ) const
    {
        const bool bNothingToPaintText = context._pTextLayout == nullptr || context._pGlyphCache == nullptr || _text.empty();
        if ( bNothingToPaintText )
            return;
        UITextLayoutRequest request{};
        if ( prepareTextLayout( context, request ) ) // 병렬 배치(`UIPaintContext`)가 이미 했으면 건너뛴다
            request.run( *context._pTextLayout );

        const UIComputedStyle* pStyle = getComputedStyle();
        const float4&          color  = UIComputedStyle::pick<UIStyleField::TextColor>( pStyle, _color );
        CanvasGlyphStyle       glyphStyle{};
        glyphStyle._outlineColor = UIComputedStyle::pick<UIStyleField::TextOutlineColor>( pStyle, _outlineColor );
        glyphStyle._outlineWidth = UIComputedStyle::pick<UIStyleField::TextOutlineWidth>( pStyle, _outlineWidth );
        for ( const LaidOutGlyph& glyph : _layoutCache._listGlyph )
        {
            glyphStyle._fontSize    = glyph._fontSize;
            glyphStyle._color       = glyph._colorRGBA == TextWidgetInternal::kWidgetColor ? color : TextWidgetInternal::unpackColor( glyph._colorRGBA, color._w );
            glyphStyle._bFauxBold   = glyph._bFauxBold;
            glyphStyle._bFauxItalic = glyph._bFauxItalic;
            (void)painter.drawGlyph( glyph._origin, glyph._face, glyph._glyphIndex, glyphStyle, *context._pGlyphCache, context._frameIndex );
        }
    }

    void TextWidget::describeAccessible( AccessibleInfo& outInfo )
    {
        outInfo._role = AccessibleRole::Text;
        if ( getAccessibleName().empty() == false )
        {
            outInfo._name = getAccessibleName();
        }
        else
        {
            outInfo._name = _displayText.empty() ? _text : string( getPlainText() ); // 배치 전에는 해석한 글이 없어 원문(키일 수 있다)을 쓴다
            if ( TextWidgetInternal::isIconOnly( outInfo._name ) )
                outInfo._name.clear(); // 아이콘 글리프는 읽을 말이 없다 — 단추 이름(`collectLabel`)에서도 빠진다
        }
        if ( outInfo._name.empty() )
            outInfo._role = AccessibleRole::None;
    }
} // namespace sw
