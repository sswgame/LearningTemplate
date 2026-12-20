/**
 * @file EditorChrome.h
 * @brief 에디터 셸의 틀(크롬)입니다. Panel, Section, Toolbar, FloatingBar, Overlay, SearchOverlay 를 제공하며 ImGui 헤더를 포함하지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @struct EditorTextExtent
     * @brief 글자 너비(숫자 "0" 의 폭)의 배수와 글자 줄 높이(`GetTextLineHeightWithSpacing`)의 배수로 적은 창 크기입니다.
     * @details 픽셀 값으로는 만들 수 없다(생성자가 `ofText` 뿐이다). 픽셀 리터럴로 정한 창은 글꼴 크기 · UI 배율이 바뀌면 내용과 어긋나고
     *          창 높이와도 무관해서 낮은 창에서 본문이 한두 줄만 남았다. 픽셀로 바꾸는 곳은 `EditorChrome::resolveTextExtent` 하나이고,
     *          거기서 주 뷰포트 작업 영역의 일정 비율로 자른다. 칸 또는 줄이 0 이하이면 그 축은 정하지 않는다(내용 크기를 따른다).
     */
    struct SW_EDITOR_API EditorTextExtent
    {
        /** @brief 글자 칸 수 @p columns 와 줄 수 @p lines 로 크기를 적습니다. */
        [[nodiscard]] static constexpr EditorTextExtent ofText( float32 columns, float32 lines ) { return EditorTextExtent{ columns, lines }; }

        float32 _columns;
        float32 _lines;

    private:
        constexpr EditorTextExtent( float32 columns, float32 lines )
            : _columns{ columns }
            , _lines{ lines }
        {
        }
    };

    /** @brief 다음 창 크기를 언제 정하는지입니다(ImGui `ImGuiCond` 의 자리). */
    enum class EditorSizeCond : uint8
    {
        Always = 0, ///< 매 프레임
        Appearing,  ///< 창이 나타날 때마다(`ImGuiCond_Appearing`)
        FirstUse    ///< 저장된 크기가 없을 때 한 번(`ImGuiCond_FirstUseEver`)
    };
} // namespace sw::editor

struct ImVec2;

namespace sw::editor
{
    /**
     * @class EditorWidth
     * @brief 입력 칸 · 영역(`EditorSize` 의 가로)의 폭입니다. 글자 칸 수 · 논리 px(`EditorPx`) · 남은 폭 채우기 가운데 하나를 이름으로 고릅니다.
     * @details 맨 float 하나가 "0 은 기본, 음수는 채우기, 양수는 화면 px" 를 함께 뜻하면 부르는 곳마다 DPI 배율을 곱하거나 빠뜨린다.
     *          float 에서 저절로 만들어지지 않으니 배율 없는 리터럴을 넘길 수 없다(언리얼 Slate 가 폭을 슬레이트 단위로만 받는 것과 같은 자리).
     *          글을 담는 칸은 `columns`, 글과 무관한 크기는 `px`, 줄 끝까지는 `fill` · `fillLeaving` 을 쓴다.
     */
    class SW_EDITOR_API EditorWidth
    {
    public:
        /** @brief 폭을 건드리지 않습니다. 부르는 쪽이 `SetNextItemWidth` · `drawPropertyRowLabel` 로 정한 폭이나 ImGui 기본 폭을 씁니다. */
        static EditorWidth inherit() { return EditorWidth{ Kind::Inherit, 0.0f }; }
        /** @brief 줄의 남은 폭을 모두 씁니다. */
        static EditorWidth fill() { return EditorWidth{ Kind::FillLeaving, 0.0f }; }
        /** @brief 줄 끝에 @p trailingScreenPx(뒤에 올 단추 · 글을 이번 프레임에 잰 화면 px)를 남기고 채웁니다. */
        static EditorWidth fillLeaving( float32 trailingScreenPx ) { return EditorWidth{ Kind::FillLeaving, trailingScreenPx }; }
        /** @brief 숫자 "0" 의 폭으로 @p count 칸입니다(`EditorChrome::measureColumns`). 글꼴 크기 · DPI 를 따릅니다. */
        static EditorWidth columns( float32 count ) { return EditorWidth{ Kind::Columns, count }; }
        /** @brief 글꼴 크기의 @p em 배입니다(`EditorChrome::measureEm`, 테마 `Layout.Field*Em` 토큰을 받는다). */
        static EditorWidth em( float32 em );
        /** @brief 96 DPI 기준 논리 px 입니다. */
        static EditorWidth px( const EditorPx& width );
        /** @brief 이번 프레임에 ImGui 로 잰 화면 px(글 폭 · 남은 폭으로 셈한 값)입니다. 리터럴은 `columns` · `px` 로 넘긴다. */
        static EditorWidth measured( float32 screenPx ) { return EditorWidth{ Kind::Screen, screenPx }; }

        /** @brief 다음 항목의 폭을 정합니다. `inherit` 면 아무것도 하지 않습니다. */
        void applyToNextItem() const;
        /** @brief 채우기(`fill` · `fillLeaving`)면 true 입니다. */
        [[nodiscard]] bool isFill() const { return _kind == Kind::FillLeaving; }
        /** @brief 채우기일 때 줄 끝에 남길 화면 px 입니다. 채우기가 아니면 0 입니다. */
        [[nodiscard]] float32 getTrailing() const { return _kind == Kind::FillLeaving ? _value : 0.0f; }
        /** @brief ImGui 크기 인자 꼴의 화면 px 입니다(0 은 위젯 기본, 음수는 그만큼 남기고 채우기). */
        [[nodiscard]] float32 toImGui() const;
        /** @brief 화면 px 로 푼 폭입니다. `inherit` 와 채우기는 지금 커서 줄의 남은 폭이고, `fillLeaving` 은 거기서 남길 몫을 뺍니다. */
        [[nodiscard]] float32 computeScreen() const;

    private:
        enum class Kind : uint8
        {
            Inherit,
            FillLeaving,
            Columns,
            Screen,
        };
        EditorWidth( Kind kind, float32 value )
            : _value( value )
            , _kind( kind )
        {
        }

    private:
        float32 _value;
        Kind    _kind;
    };

    /**
     * @class EditorHeight
     * @brief 영역의 높이입니다. `EditorWidth` 의 세로 판이고 글자 칸 수 대신 줄 수(`lines`)를 받습니다.
     * @details 세로에 글자 칸 수를, 가로에 줄 수를 넘기지 못하게 두 축을 다른 형식으로 둔다.
     */
    class SW_EDITOR_API EditorHeight
    {
    public:
        /** @brief 위젯 기본 높이입니다(자식 창은 남은 높이 전부, 표는 내용 높이, 목록 상자는 약 7 줄). */
        static EditorHeight inherit() { return EditorHeight{ Kind::Inherit, 0.0f }; }
        /** @brief 남은 높이를 모두 씁니다. */
        static EditorHeight fill() { return EditorHeight{ Kind::FillLeaving, 0.0f }; }
        /** @brief 아래에 @p trailingScreenPx(뒤에 올 줄 · 단추를 이번 프레임에 잰 화면 px)를 남기고 채웁니다. */
        static EditorHeight fillLeaving( float32 trailingScreenPx ) { return EditorHeight{ Kind::FillLeaving, trailingScreenPx }; }
        /** @brief 줄 간격을 포함한 글 줄 @p count 줄입니다(`ImGui::GetTextLineHeightWithSpacing`). */
        static EditorHeight lines( float32 count ) { return EditorHeight{ Kind::Lines, count }; }
        /** @brief 96 DPI 기준 논리 px 입니다. */
        static EditorHeight px( const EditorPx& height );
        /** @brief 이번 프레임에 ImGui 로 잰 화면 px 입니다. 리터럴은 `lines` · `px` 로 넘긴다. */
        static EditorHeight measured( float32 screenPx ) { return EditorHeight{ Kind::Screen, screenPx }; }

        /** @brief ImGui 크기 인자 꼴의 화면 px 입니다(0 은 위젯 기본, 음수는 그만큼 남기고 채우기). */
        [[nodiscard]] float32 toImGui() const;

    private:
        enum class Kind : uint8
        {
            Inherit,
            FillLeaving,
            Lines,
            Screen,
        };
        EditorHeight( Kind kind, float32 value )
            : _value( value )
            , _kind( kind )
        {
        }

    private:
        float32 _value;
        Kind    _kind;
    };

    /**
     * @class EditorSize
     * @brief 자식 창 · 표 · 목록 상자 · 여러 줄 칸처럼 가로 · 세로를 함께 받는 위젯의 크기입니다.
     * @details 맨 `ImVec2` 를 받으면 부르는 곳마다 DPI 배율을 곱하거나 빠뜨린다. 축마다 `EditorWidth` · `EditorHeight` 로 받아 배율 없는 리터럴이 들어올 길을 막는다.
     */
    class SW_EDITOR_API EditorSize
    {
    public:
        EditorSize( const EditorWidth& width, const EditorHeight& height )
            : _width( width )
            , _height( height )
        {
        }

        /** @brief 두 축 모두 위젯 기본입니다(자식 창이면 남은 영역 전부). */
        static EditorSize inherit() { return EditorSize{ EditorWidth::inherit(), EditorHeight::inherit() }; }
        /** @brief 남은 영역을 두 축 모두 채웁니다. */
        static EditorSize fill() { return EditorSize{ EditorWidth::fill(), EditorHeight::fill() }; }
        /** @brief 96 DPI 기준 논리 px 두 값입니다. */
        static EditorSize px( const EditorPx& width, const EditorPx& height ) { return EditorSize{ EditorWidth::px( width ), EditorHeight::px( height ) }; }
        /** @brief 이번 프레임에 ImGui 로 잰 화면 px 두 값입니다. */
        static EditorSize measured( float32 screenWidth, float32 screenHeight ) { return EditorSize{ EditorWidth::measured( screenWidth ), EditorHeight::measured( screenHeight ) }; }
        /** @brief 이번 프레임에 잰 화면 px 크기(`EditorChrome::measureTextExtent` · 그림 크기)입니다. */
        static EditorSize measured( const ImVec2& screenSize );

        /** @brief 높이만 @p height 로 바꾼 크기입니다. */
        [[nodiscard]] EditorSize withHeight( const EditorHeight& height ) const { return EditorSize{ _width, height }; }

        /** @brief ImGui 크기 인자입니다. `ImVec2` 는 전방 선언만 있어 부르는 쪽(.cpp)이 `<imgui.h>` 를 include 한다. */
        [[nodiscard]] ImVec2 toImGui() const;

    private:
        EditorWidth  _width;
        EditorHeight _height;
    };
} // namespace sw::editor

namespace sw::editor
{
    // ------------------------------------------------------------------------------
    // 1) Panel Flags & Descs
    // ------------------------------------------------------------------------------
    ENUM( Flags )
    enum class EditorPanelFlags : uint8
    {
        None            = 0,
        NoCollapse      = BitUtil::bit( 0 ),
        MenuBar         = BitUtil::bit( 1 ),
        NoScrollbar     = BitUtil::bit( 2 ),
        NoPadding       = BitUtil::bit( 3 ),
        UnsavedDocument = BitUtil::bit( 4 )
    };

    // ------------------------------------------------------------------------------
    // 2) Section Flags & Descs
    // ------------------------------------------------------------------------------
    ENUM( Flags )
    enum class EditorSectionFlags : uint8
    {
        None                = 0,
        Border              = BitUtil::bit( 0 ),
        ResizeX             = BitUtil::bit( 1 ),
        HorizontalScrollbar = BitUtil::bit( 2 ),
        NoScrollbar         = BitUtil::bit( 3 ),
        NoScrollWithMouse   = BitUtil::bit( 4 ),
        FillRemaining       = BitUtil::bit( 5 ) ///< Child 높이를 아래쪽 한 줄만 남기고 채운다
    };

    /** @brief 섹션(스크롤 가능한 자식 영역)을 여는 설정입니다. */
    struct EditorSectionDesc
    {
        const utf8*        _pID{ "##Section" };
        EditorSize         _childSize{ EditorSize::inherit() };
        EditorSectionFlags _flags{ EditorSectionFlags::None };
    };
} // namespace sw::editor

namespace sw::editor
{
    // ------------------------------------------------------------------------------
    // 3) FloatingBar Flags & Descs
    // ------------------------------------------------------------------------------
    ENUM( Flags )
    enum class EditorFloatingBarFlags : uint8
    {
        None                    = 0,
        AutoResize              = BitUtil::bit( 0 ),
        NoMove                  = BitUtil::bit( 1 ),
        PassThroughWhenDisabled = BitUtil::bit( 2 )
    };

    /** @brief 플로팅 바를 여는 설정입니다. */
    struct SW_EDITOR_API EditorFloatingBarDesc
    {
        const utf8*            _pID;
        float2                 _anchorPosition;
        float2                 _pivot;
        EditorWidth            _maxWidth; ///< 정하면(`inherit` 가 아니면) 이 너비로 자르고 가로 스크롤로 넘긴다. 호출하는 패널보다 넓어지지 않게 하기 위해서다
        EditorFloatingBarFlags _flags;
        uint8                  _bEnabled : 1;

        /** @brief AutoResize, NoMove, PassThroughWhenDisabled 를 합친 기본값입니다. */
        EditorFloatingBarDesc();
    };
} // namespace sw::editor

namespace sw::editor
{
    // ------------------------------------------------------------------------------
    // 4) Overlay Flags & Descs
    // ------------------------------------------------------------------------------
    ENUM( Flags )
    enum class EditorOverlayFlags : uint16
    {
        None               = 0,
        NoTitleBar         = BitUtil::bit( 0 ),
        NoResize           = BitUtil::bit( 1 ),
        NoMove             = BitUtil::bit( 2 ),
        NoInputs           = BitUtil::bit( 3 ),
        NoNav              = BitUtil::bit( 4 ),
        AutoResize         = BitUtil::bit( 5 ),
        NoFocusOnAppearing = BitUtil::bit( 6 ),
        NoSavedSettings    = BitUtil::bit( 7 ),
        NoDecoration       = BitUtil::bit( 8 )
    };

    /** @brief 오버레이를 여는 설정입니다. */
    struct EditorOverlayDesc
    {
        const utf8*        _pID{ "##Overlay" };
        bool*              _pOpen{ nullptr };
        float2             _anchorPosition{ 0.0f, 0.0f };
        float2             _pivot{ 0.0f, 0.0f };
        EditorTextExtent   _size{ EditorTextExtent::ofText( 0.0f, 0.0f ) }; ///< 0 이면 그 축은 정하지 않는다(내용 크기)
        EditorOverlayFlags _flags{ EditorOverlayFlags::NoSavedSettings };
        EditorPx           _rounding{ 0.0f };   ///< 0 이면 테마 값
        EditorPx           _borderSize{ 0.0f }; ///< 0 이면 테마 값
        float32            _bgAlpha{ -1.0f };
    };
} // namespace sw::editor

namespace sw::editor
{
    // ------------------------------------------------------------------------------
    // 5) Search Overlay: 뷰포트 중앙의 검색 팝업(커맨드 팔레트, 퀵 런처)
    // ------------------------------------------------------------------------------
    /** @brief 검색 오버레이를 여는 설정입니다. */
    struct EditorSearchOverlayDesc
    {
        const utf8*      _pID{ "##SearchOverlay" };
        bool*            _pOpen{ nullptr };
        EditorTextExtent _size{ EditorTextExtent::ofText( 77.0f, 19.0f ) };
        float32          _viewportYFrac{ 0.28f };
        EditorPx         _rounding{ 8.0f };
        EditorPx         _borderSize{ 1.5f };
        float32          _bgAlpha{ 0.96f };      ///< 바탕은 테마 오버레이 색(`getOverlayBgColor`)에 이 알파를 곱한다
        float32          _borderAlpha{ 0.75f };  ///< 테두리는 테마 강조색에 이 알파를 곱한다
        bool             _bFocusOnOpen{ false }; ///< 오버레이가 보이는 프레임에 입력칸으로 키보드 포커스를 옮긴다(쓴 뒤 내리는 것은 부른 쪽이다)
    };
} // namespace sw::editor

namespace sw::editor
{
    // ------------------------------------------------------------------------------
    // 6) EditorChromeScope · EditorChrome 클래스
    // ------------------------------------------------------------------------------
    class EditorChildScope; // Common/Widgets/EditorWidgets.h

    /**
     * @class EditorChromeScope
     * @brief `EditorChrome` 이 연 창(패널 · 플로팅 바 · 오버레이) · 도구줄 묶음 · 묶음 · 막힌 구간의 범위입니다. 범위 끝에서 그 구간을 닫고, 열 때 넣은 스타일을 되돌립니다.
     * @details ImGui 는 `Begin` · `BeginGroup` · `BeginDisabled` 의 반환값과 상관없이 짝을 부르게 한다. 짝과 스타일 개수를 범위가 들어 begin · end 를 맞출 스택이 없다.
     *          쓰는 꼴: `if ( const EditorChromeScope panel = EditorChrome::beginPanel( pTitle, &bOpen ) )`. 보임은 이름 붙은 변수로만 읽는다.
     *          묶음 · 막힘은 블록으로 감싼다: `{ const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bBusy ); … }`. 닫는 곳은 블록 끝이다.
     *          짝을 부르는 몸통(소멸자 · `beginGroup` · `beginDisabled`)은 ImGui 위젯 어댑터 `EditorWidgets.cpp` 에 있다(원시 짝 함수 금지를 받지 않는 파일).
     */
    class SW_EDITOR_API EditorChromeScope
    {
    public:
        EditorChromeScope( EditorChromeScope&& other ) noexcept;
        EditorChromeScope( const EditorChromeScope& )            = delete;
        EditorChromeScope& operator=( EditorChromeScope&& )      = delete;
        EditorChromeScope& operator=( const EditorChromeScope& ) = delete;
        ~EditorChromeScope();

        [[nodiscard]] bool isVisible() const& { return _bVisible != 0; }
        bool               isVisible() const&& = delete;
        explicit           operator bool() const& { return _bVisible != 0; }
        explicit           operator bool() const&& = delete;

        /**
         * @brief `EditorWidgets::beginResetToDefaultGroup` 의 묶음을 닫고, @p bDiffersFromDefault 이고 묶음 위에서 휠클릭(`EditorInputGUI::wasItemResetRequested`)했으면 true 입니다.
         *        묶음 위에 포인터가 있으면 @p outbHovered 가 true 입니다(칸 위 단축키 Ctrl+C · Ctrl+V).
         * @details 기본값과 같은 칸은 아무 일도 하지 않는다(되돌리기 단추가 보이는 칸과 같은 조건, 언리얼의 노란 화살표 자리). true 면 부른 쪽이 그 칸의 되돌리기 명령을 부른다.
         *          돌아온 뒤의 "마지막 항목" 은 묶음 안의 마지막 위젯이라 뒤의 표식 · 툴팁이 예전 자리(벡터의 마지막 축 · 경로 칸의 입력란)에 붙는다.
         */
        [[nodiscard]] bool finishResetToDefaultGroup( bool bDiffersFromDefault, bool& outbHovered );

    private:
        friend class EditorChrome;
        enum class Kind : uint8
        {
            None = 0, ///< 아무것도 열지 않았다(제목 없는 패널 · 뷰포트 없는 검색 오버레이)
            Window,   ///< `End`
            Group,    ///< `EndGroup`
            Indent    ///< `Unindent( _indent )`
        };

        EditorChromeScope( Kind kind, bool bVisible )
            : _kind( kind )
            , _bVisible( bVisible ? SW_TRUE : SW_FALSE )
            , _bDisabled( SW_FALSE )
        {
        }
        /** @brief 범위 끝까지 항목을 막습니다(`BeginDisabled`). */
        void disable();

    private:
        Kind    _kind;
        uint8   _styleColorCount = 0; ///< 범위 끝에서 되돌릴 `EditorStyleScope::pushDetached` 개수
        uint8   _styleVarCount   = 0;
        uint8   _bVisible  : 1;
        uint8   _bDisabled : 1; ///< 막힌 구간 · 막힌 플로팅 바(`BeginDisabled`)
        float32 _indent = 0.0f; ///< `Kind::Indent` 가 되돌릴 들여쓰기 폭
    };

    class SW_EDITOR_API EditorChrome
    {
    public:
        /** @brief 도킹 패널을 엽니다. 거짓이면 접혔거나 탭이 가려진 상태입니다. */
        [[nodiscard]] static EditorChromeScope beginPanel( const utf8* pTitle, bool* pOpen, EditorPanelFlags flags = EditorPanelFlags::None );
        /** @brief 지금 그리는 창(`beginPanel` 과 `endPanel` 사이)의 ImGui 창 id 입니다. */
        static uint32 getCurrentWindowID();
        /** @brief 키보드 포커스가 있는 창의 뿌리 창 id 입니다(패널 안 자식 창이면 그 패널 창). 포커스 창이 없으면 0 이고, 메뉴 · 팝업이 포커스면 그 창이라 어느 패널과도 맞지 않는다. */
        static uint32 findFocusedRootWindowID();
        /** @brief 다음 패널의 FirstUseEver 크기와 위치를 정합니다. 크기는 `resolveTextExtent` 로 정하고, 위치는 주 뷰포트 가운데입니다. 칸 또는 줄이 0 이하이면 아무것도 하지 않습니다. */
        static void setNextPanelSize( const EditorTextExtent& extent );
        /** @brief 다음 창의 크기를 @p cond 때에 정합니다(`ImGui::SetNextWindowSize` 를 직접 부르지 않는 입구). 크기는 `resolveTextExtent` 로 정합니다. */
        static void setNextWindowExtent( const EditorTextExtent& extent, EditorSizeCond cond );
        /**
         * @brief 글자 칸 · 줄 수를 픽셀로 바꿉니다. 칸 수 × 숫자 "0" 의 폭, 줄 수 × 글자 줄 높이이고 각 축을 주 뷰포트 작업 영역의 90 % 로 자릅니다.
         * @details 작은 창에서도 닫기 단추가 화면 안에 남게 하는 상한이다. 0 이하인 축은 0 을 돌려 정하지 않는다.
         */
        [[nodiscard]] static float2 resolveTextExtent( const EditorTextExtent& extent );
        /**
         * @brief 글자 칸 · 줄 수를 ImGui 크기 인자(`BeginChild` · `BeginTable`)로 바꿉니다. 0 인 축은 0(남은 영역을 채움)이고, `resolveTextExtent` 와 달리 뷰포트 비율로 자르지 않는다(부모 영역 안에 놓이는 크기).
         * @details child · table 크기를 픽셀 리터럴로 적지 않게 하는 입구다. 음수 칸은 ImGui 규칙대로 오른쪽(아래) 여백이다.
         *          `ImVec2` 는 전방 선언만 둔다 — 부르는 쪽은 이미 `<imgui.h>` 를 include 한 뷰 코드다(프로젝트 헤더가 ImGui 를 끌지 않는다).
         */
        [[nodiscard]] static ImVec2 measureTextExtent( const EditorTextExtent& extent );
        /**
         * @brief 다음 항목(입력란 · 콤보)의 폭을 숫자 "0" 폭의 @p columns 배로 정합니다(`ImGui::SetNextItemWidth` 를 숫자 리터럴로 부르지 않는 입구).
         * @details 음수면 ImGui 규칙대로 오른쪽 여백이 그 칸 수만큼 남는 폭입니다. 글꼴 크기(UI 배율 포함)를 따라가므로 배율을 따로 곱하지 않는다.
         */
        static void setNextItemWidthColumns( float32 columns );
        /** @brief 폭 @p itemWidth 인 다음 항목(글 · 단추)이 지금 칸의 오른쪽 끝에 붙도록 커서를 옮깁니다. 칸이 좁으면 옮기지 않는다(왼쪽으로 넘어가 잘리지 않게). */
        static void alignNextRight( float32 itemWidth );
        /** @brief 숫자 "0" 폭의 @p columns 배인 폭입니다(`setNextItemWidthColumns` 와 같은 값 — 줄바꿈 판단에 쓴다). */
        [[nodiscard]] static float32 measureColumns( float32 columns );
        /** @brief 글꼴 크기의 @p em 배인 화면 폭입니다. 테마 `Layout.Field*Em` 토큰을 화면 px 로 푸는 한 곳이다. */
        [[nodiscard]] static float32 measureEm( float32 em );
        /**
         * @brief -/+ 단추가 붙은 숫자 칸(`ImGui::InputInt( …, step )`)이 숫자 @p digitColumns 자리를 보이는 폭입니다(숫자 칸 + 단추 둘).
         * @details `SetNextItemWidth` 는 단추까지 포함한 폭이라 숫자 칸 폭만 주면 숫자가 몇 픽셀로 눌렸다(uiaudit 20 · 31).
         */
        [[nodiscard]] static float32 measureStepperInput( float32 digitColumns );
        /** @brief 단추(`ImGui::SmallButton` · `ImGui::Button` 은 좌우 안쪽 여백이 같다)의 폭입니다(글자 + 좌우 안쪽 여백) — `sameLineIfFits` 의 인자로 쓴다. 수를 미리 모르는 단추 줄(선택지마다 하나)이 창 밖으로 나가지 않게 한다. */
        [[nodiscard]] static float32 measureSmallButton( const utf8* pLabel );
        /** @brief `ImGui::ArrowButton` 의 폭입니다(정사각 — 프레임 높이). 글자 칩(`EditorButtonShape::Chip`)은 `ImGui::Button` 이므로 `measureSmallButton` 으로 잰다. */
        [[nodiscard]] static float32 measureArrowButton();
        /** @brief `ImGui::Checkbox` · `ImGui::RadioButton` 의 폭입니다(네모 칸 + 글자가 있으면 안쪽 간격 + 글자) — `sameLineIfFits` 의 인자로 쓴다. */
        [[nodiscard]] static float32 measureCheckbox( const utf8* pLabel );
        /**
         * @brief 다음 항목(폭 @p itemWidth)이 이 줄 오른쪽 끝 안에 들어가면 같은 줄에 이어 놓고, 아니면 줄을 바꿉니다.
         * @details 도구 줄이 창보다 길면 오른쪽 항목이 창 밖에 놓여 누를 수 없다(좁은 창 · 넓은 도크 · 기본 배치 변경). 사람도 시나리오도 닿을 수 있어야 한다.
         */
        static void sameLineIfFits( float32 itemWidth );
        /**
         * @brief 앞 항목과 같은 줄에 이어 놓을 때 남는 폭입니다(창 오른쪽 안쪽 여백까지). `sameLineIfFits` 와 같은 끝을 쓴다.
         * @details `GetContentRegionAvail` 은 다음 줄 기준이라 같은 줄에 늘이는 항목(검색 칸)이 창 밖으로 넘쳤다.
         */
        [[nodiscard]] static float32 getRemainingLineWidth();
        /** @brief 메인 뷰포트의 위치와 크기를 얻습니다. */
        [[nodiscard]] static bool tryGetMainViewportRect( float2& outPosition, float2& outSize );

        /** @brief 섹션(스크롤 가능한 자식 영역)을 엽니다. 범위 끝에서 닫힙니다(`EditorWidgets::beginChild` 와 같은 범위). */
        [[nodiscard]] static EditorChildScope beginSection( const EditorSectionDesc& desc );

        /** @brief 가로 툴바 묶음을 엽니다. 늘 보입니다. */
        [[nodiscard]] static EditorChromeScope beginToolbar();

        /**
         * @brief 항목 묶음(`BeginGroup`)을 엽니다. 범위가 끝나면 묶음 전체가 "마지막 항목" 이 되어, 뒤의 `SameLine` · 호버 검사 · 툴팁이 묶음에 걸린다.
         * @details 언리얼 SHorizontalBox · 유니티 `BeginHorizontal` 자리다. 스타일을 넣지 않는 점만 `beginToolbar` 와 다르다.
         */
        [[nodiscard]] static EditorChromeScope beginGroup();

        /**
         * @brief @p bDisabled 면 범위 동안 항목을 막습니다(흐리게 그리고 입력을 받지 않는다, `BeginDisabled`). false 면 아무것도 바꾸지 않는다.
         * @details 막힌 항목에도 툴팁은 뜬다(`EditorWidgets::drawTooltip`). 막는 까닭을 보일 단추 · 토글은 이 범위 대신 desc 의 `_pDisabledReason` 을 쓴다.
         */
        [[nodiscard]] static EditorChromeScope beginDisabled( bool bDisabled = true );
        /** @brief 범위 끝까지 커서 시작 x 를 @p width 만큼 들여씁니다(`ImGui::Indent` 자리, 0 이면 스타일의 `IndentSpacing`). 깊이 있는 목록 행이 쓴다. id 는 바뀌지 않는다. */
        [[nodiscard]] static EditorChromeScope beginIndent( const EditorPx& width );

        /** @brief 플로팅 바를 엽니다. */
        [[nodiscard]] static EditorChromeScope beginFloatingBar( const EditorFloatingBarDesc& desc );

        /** @brief 오버레이를 엽니다. */
        [[nodiscard]] static EditorChromeScope beginOverlay( const EditorOverlayDesc& desc );

        /** @brief 뷰포트 중앙 검색 오버레이를 엽니다. */
        [[nodiscard]] static EditorChromeScope beginSearchOverlay( const EditorSearchOverlayDesc& desc );
    };
} // namespace sw::editor
