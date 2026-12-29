/**
 * @file TextWidget.h
 * @brief 텍스트 한 줄이나 한 문단을 그리는 위젯입니다(UMG 의 TextBlock, 유니티의 Label, Godot 의 Label 에 해당).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Text/RichTextParser.h"
#include "Engine/Text/TextLayoutEngine.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct UIActionGlyphSource;

    class LocalizationSubsystem;

    /**
     * @struct UITextLayoutRequest
     * @brief 텍스트 위젯 하나의 배치 인자와 결과 칸입니다(`TextWidget::prepareTextLayout`). 서로 다른 요청은 서로 다른 배치기에서 함께 돌 수 있습니다.
     */
    struct UITextLayoutRequest
    {
        string_view                 _text{};               ///< 위젯이 든 평문(위젯을 고치기 전까지 유효)
        TextLayoutStyle             _style{};              ///< 배치 스타일
        FontFallbackChain           _chain{};              ///< 스타일 글꼴의 면 연쇄. 모으는 스레드가 열었다(`TextLayoutEngine::openFaces`) — `run` 은 글꼴 서비스에서 다시 찾지 않는다
        float32                     _maxWidth{ 0.0f };     ///< 픽셀 맞춤 여유를 더한 너비
        const vector<RichTextSpan>* _pListSpan{ nullptr }; ///< 리치 텍스트 구간(없으면 nullptr)
        TextLayoutResult*           _pOutput{ nullptr };   ///< 위젯의 배치 캐시

        /** @brief @p engine 으로 배치해 결과 칸을 채웁니다. */
        void run( TextLayoutEngine& engine ) const { engine.layout( _text, _style, _chain, _maxWidth, *_pOutput, _pListSpan ); }
    };

    /**
     * @class TextWidget
     * @brief 텍스트를 배치(`TextLayoutEngine`)해 글리프 사각형으로 칠합니다.
     * @details 원하는 크기는 측정으로 구한다(글자 배율 `gv_uiTextScale` 을 곱한 크기이며 하한은 `UIScaleSettings::kMinScaledFontSize`, 줄 바꿈이면 가용 너비 안에서).
     *          칠할 때는 위젯 너비로 배치하고 결과를 캐시한다(텍스트, 스타일, 너비, 글자 배율, 방향이 같으면 다시 배치하지 않는다). 텍스트나 스타일이 바뀌면 `Layout`, 색만 바뀌면 `Paint` 이다.
     *          문단 방향은 이 위젯의 흐름 방향(`isRightToLeft`)이다. `_bRichText` 면 `[b]`, `[i]`, `[color=]`, `[size=]` 표기를 읽는다(`RichTextParser`).
     *          글리프 아틀라스를 쓰므로 페이지가 비워지면(세대가 오르면) 다시 칠한다.
     *          `_text` 는 현지화 키이거나 텍스트 그대로이고, 보이는 텍스트는 측정과 칠하기 때 컨텍스트의 문화권으로 해석해 텍스트 버전과 함께 캐시한다.
     *          언어가 바뀌면 `UISubsystem` 이 `onTextRevisionChanged` 로 알려 다시 해석하고 다시 측정한다(언리얼 FText 의 TextRevision 에 해당).
     */
    REFLECT( Category = "UI", DisplayName = "Text", Tooltip = "Draws a line or paragraph of text" )
    class SW_API TextWidget : public Widget
    {
    public:
        REFLECT_BODY( Override );

        TextWidget();
        ~TextWidget() override;

        /**
         * @brief 텍스트를 바꿉니다. 현지화 키 · 인자가 있는 현지화 메시지(`SW_LOCALIZED_MESSAGE( … ).str()`)이거나 텍스트 그대로여야 합니다(`Menu.Pause.Title`, `Paused`). 바뀌면 Layout 입니다.
         * @details 보이는 텍스트는 그릴 때 `LocalizedText::resolve` 로 해석한다. 테이블에 없으면 텍스트 그대로 쓴다. 코드는 키 · 메시지를 넣는다
         *          (`SW_LOCTEXT` 로 미리 해석한 텍스트를 넣으면 언어를 바꿔도 그대로다). 사용자가 입력한 텍스트처럼 해석하면 안 되는 텍스트는 `setLocalized( false )` 를 쓴다
         *          (뷰모델 칸에 묶인 위젯은 늘 푸므로 칸에 `LocalizedMessage::literal` 로 넣는다).
         */
        void          setText( string_view text );
        const string& getText() const { return _text; }
        /** @brief `_text` 칸 이름입니다(바인딩이 글 칸을 알아본다). */
        static const PropertyName& getTextPropertyName();
        /** @brief 마지막 측정이나 칠하기가 해석한 보이는 텍스트입니다(해석 전이면 빈 문자열). */
        const string& getDisplayText() const { return _displayText; }
        /** @brief 텍스트를 현지화 키로 해석할지 정합니다(기본 true). 바뀌면 Layout 입니다. */
        void setLocalized( bool bLocalized );
        bool isLocalized() const { return _bLocalized; }
        void onTextRevisionChanged() override;
        void onInputGlyphsChanged() override;
        /** @brief 배치 스타일을 바꿉니다. 바뀌면 Layout 입니다. */
        void                   setTextStyle( const TextLayoutStyle& style );
        const TextLayoutStyle& getTextStyle() const { return _style; }
        /** @brief 텍스트 색(직선 RGBA)을 바꿉니다. 바뀌면 Paint 만 합니다. */
        void          setColor( const float4& color );
        const float4& getColor() const { return _color; }
        /** @brief 외곽선(색, 두께는 UI 단위)을 바꿉니다. Paint 만 합니다. */
        void setOutline( const float4& color, float32 width );
        /** @brief 리치 텍스트 표기를 읽을지 바꿉니다. Layout 입니다. */
        void setRichText( bool bRichText );
        bool isRichText() const { return _bRichText; }

        bool usesGlyphAtlas() const override { return true; }
        /** @brief 글(리치 텍스트 표기를 벗긴 보이는 글)을 이름으로 내보입니다. `accessibleName` 이 있으면 그것을 읽습니다. 글이 비거나 아이콘 글자(사용자 정의 영역)뿐이면 역할 `None` 입니다. */
        void describeAccessible( AccessibleInfo& outInfo ) override;
        /** @brief 글 색 · 외곽선 · 글자 크기를 자기 값으로 씁니다(스타일 전환의 "한쪽만 정한 필드"). */
        void fillOwnStyle( UIStyleState styleStates, UIOwnStyle& outStyle ) const override;

        /**
         * @brief 이번 칠하기에 배치를 다시 해야 하면 인자를 @p outRequest 에 담고 true 입니다. 배치 캐시를 채운 것으로 표시하므로 true 를 받은 쪽은 칠하기 전에 `run` 해야 합니다.
         * @details 칠하기(`paint`)와 그 앞의 병렬 배치(`UIPaintContext`)가 같은 판정을 씁니다. 해석 · 리치 텍스트 파싱 · 면 연쇄 열기까지 여기서 끝내 `run` 은 배치만 합니다.
         */
        [[nodiscard]] bool prepareTextLayout( const UIPaintContext& context, UITextLayoutRequest& outRequest ) const;

        /**
         * @brief `paint` 가 그릴 글리프를 캐시에 만들고 사용 표시를 합니다. 배치(`prepareTextLayout` · `run`)가 끝난 뒤에 부릅니다.
         * @details 그리기 순회가 병렬 칠하기 앞에서 그리기 순서로 부른다. 래스터화 순서가 직렬 칠하기와 같아 아틀라스 배치가 같다.
         */
        void prepareGlyphs( const UIPaintContext& context ) const;

        /** @brief 마지막 칠하기의 배치 결과입니다(테스트와 커서 위치용). */
        const TextLayoutResult& getLastLayout() const { return _layoutCache; }
        /**
         * @brief 배치된 폭 @p width 에서 텍스트가 넘쳐도 되는 여유(UI 단위)입니다 — 픽셀 맞춤(UILayoutPass)이 양 끝을 반올림해 줄인 물리 픽셀 하나(1 / @p uiScale)다.
         * @details 그리기의 배치가 이 여유를 더한 폭으로 줄을 나눈다. 넘침을 재는 쪽(자막 배치 보고)도 같은 값을 쓴다.
         */
        static float32 computeSnapSlack( float32 width, float32 uiScale ) { return width > 0.0f && uiScale > 0.0f ? 1.0f / uiScale : 0.0f; }

    protected:
        /** @brief 바인딩이 쓴 필드에 맞춰 무효화합니다(색과 외곽선은 그리기만, 텍스트와 스타일은 배치 캐시를 버리고 레이아웃). */
        void   onBoundPropertyChanged( const PropertyInfo& property ) override;
        float2 computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const override;
        void   paint( CanvasPainter& painter, const UIPaintContext& context ) const override;

    private:
        /** @brief 칸마다 할 무효화 표입니다. 비공개 칸 이름을 `SW_PROPERTY_NAME_TEXT` 로 적어야 해 클래스의 멤버이고 `.cpp` 에서 정의합니다. */
        struct BoundProperty;

        /** @brief 글꼴 @p font · 크기 @p fontSize(겉모습이 정한 값, 없으면 자기 값)에 글자 배율과 이 위젯의 흐름 방향을 적용한 배치 스타일입니다. */
        TextLayoutStyle makeLayoutStyle( const FontDesc& font, float32 fontSize, float32 textScale ) const;
        /** @brief 배치할 평문입니다. 리치 텍스트면 표기를 뺀 텍스트이며, 파싱은 텍스트가 바뀔 때 한 번만 합니다. */
        string_view getPlainText() const;
        /** @brief 리치 텍스트 구간입니다(리치 텍스트가 아니면 nullptr). */
        const vector<RichTextSpan>* getSpans() const;
        /** @brief 텍스트나 스타일이 바뀌었을 때 호출합니다. 해석 결과, 배치 캐시, 리치 텍스트 파싱을 버리고 Layout 으로 무효화합니다. */
        void invalidateText();
        /**
         * @brief 보이는 텍스트를 문화권 @p pLocalization 의 버전 @p textRevision 으로 해석하고, 액션 태그(`[action=이름]`)를 @p pActionGlyphs 의 글리프로 바꿉니다.
         *        같은 버전이면 캐시를 쓰고, 바뀌면 배치와 리치 텍스트 캐시를 버립니다.
         */
        void resolveDisplayText( const LocalizationSubsystem* pLocalization, uint32 textRevision, const UIActionGlyphSource* pActionGlyphs ) const;

    private:
        PROPERTY( DisplayName = "Text", Meta = "Localizable, LocalizableIf=_bLocalized", Tooltip = "Localization key, or the text itself when the tables have no such key" )
        string _text{};
        PROPERTY( DisplayName = "Style" )
        TextLayoutStyle _style{};
        PROPERTY( DisplayName = "Color" )
        float4 _color{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( DisplayName = "Outline Color" )
        float4 _outlineColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( DisplayName = "Outline Width", Min = 0.0, Meta = "Units=ui" )
        float32 _outlineWidth{ 0.0f };

        mutable string _displayText;     ///< 해석한 보이는 텍스트입니다(`_bDisplayValid` 일 때 유효).
        mutable uint32 _displayRevision; ///< 그 해석의 텍스트 버전입니다.

        mutable RichTextParseResult _richText;         ///< 리치 텍스트 파싱 결과입니다(`_bRichParsed` 일 때 유효).
        mutable TextLayoutResult    _layoutCache;      ///< 마지막 칠하기의 배치입니다.
        mutable float32             _layoutWidth;      ///< 그 배치의 너비입니다.
        mutable float32             _layoutFontSize;   ///< 그 배치의 폰트 크기입니다(글자 배율 포함).
        mutable const void*         _pLayoutStyle;     ///< 그 배치를 만든 계산된 스타일입니다(바뀌면 폰트가 바뀌므로 다시 배치합니다).
        mutable uint8               _bLayoutValid : 1; ///< 배치 캐시가 지금 텍스트와 스타일의 것인지 나타냅니다.
        mutable uint8               _bLayoutRTL   : 1; ///< 그 배치의 문단 방향입니다.
        PROPERTY( DisplayName = "Rich Text", Tooltip = "Read [b] [i] [color=] [size=] markup" )
        uint8 _bRichText : 1;
        PROPERTY( DisplayName = "Localized", Tooltip = "Resolve the text as a localization key (off for text the player typed)" )
        uint8         _bLocalized    : 1;
        mutable uint8 _bDisplayValid : 1; ///< `_displayText` 가 지금 텍스트와 버전의 것인지 나타냅니다.
        mutable uint8 _bHasActionTag : 1; ///< 해석한 텍스트에 액션 태그가 있었는지 나타냅니다(입력 장치가 바뀌면 다시 해석합니다).
        mutable uint8 _bRichParsed   : 1; ///< `_richText` 가 지금 텍스트의 것인지 나타냅니다.
    };
} // namespace sw
