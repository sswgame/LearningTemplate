/**
 * @file EditorPanelTitles.h
 * @brief 패널 · 팝업 창의 보이는 이름 · 아이콘 표(`editor/panels/editor.panels.xml`)와 ImGui 창 이름입니다.
 * @details 패널의 제목(`EditorPanel::getPanelTitle`)은 창 ID 이고 도킹 배치 · 포커스 · 테스트가 그 이름으로 창을 찾는다 — 언어와 무관하게 고정한다.
 *          보이는 이름은 이 표의 영어 원문을 지금 언어로 푼 것이고, ImGui 창 이름은 "아이콘  보이는 이름###제목" 이다(언리얼 탭의 표시 이름 · 탭 ID 와 같은 나눔).
 *          패널의 아이콘은 이 표의 줄 하나가 정한다 — 탭 · 제목 막대 · Panel 메뉴 · Assets 메뉴 · 패널의 빈 상태 그림이 모두 여기서 온다(언리얼 탭 스포너의 아이콘 · 유니티 `titleContent` 자리).
 *          창을 이름으로 찾는 곳(`FindWindowByName` · `SetWindowFocus` · `DockBuilderDockWindow`)은 `makeWindowID` 를 넘긴다 — ImGui 는 "###" 뒤만 해시한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief ImGui 창 이름입니다(자기 버퍼를 든 값 — 호출 인자로 바로 넘긴다). "###" 뒤가 창 ID 라 자르지 않고 늘어난다. */
    using EditorWindowName = StringBuilder<constant::buffer::kMax256>;

    /** @brief 창 하나의 보이는 이름입니다. */
    REFLECT()
    struct SW_EDITOR_API EditorPanelTitles
    {
        REFLECT_BODY();
        PROPERTY( Required, Meta = "NotLocalizable", Tooltip = "Panel title the code returns (getPanelTitle) - the window ID" )
        string _title{};
        PROPERTY( Required, Meta = "Localizable", Tooltip = "Name on the tab and the title bar (English source - the text is its localization key)" )
        string _label{};
        PROPERTY( Required, Meta = "NotLocalizable", Tooltip = "Icon name in the editor icon table - shown on the tab, in the Panel menu and in the panel's empty state" )
        string _icon{};

        /** @brief "아이콘  보이는 이름###제목" 입니다. 표에 줄이 없으면 오류를 한 번 남기고 제목을 보인다(빠진 줄이 화면에 드러나게). 메뉴 항목의 이름표로도 쓴다(ID 는 제목). */
        static EditorWindowName makeWindowName( const utf8* pTitle );
        /** @brief 제목 @p pTitle 인 패널의 아이콘 글리프입니다(패널의 빈 상태에 크게 그린다). 줄이 없거나 아이콘 이름이 비었으면 nullptr 입니다. 표를 다시 읽기(언어 바꿈) 전까지 유효하다 — 그리는 호출에 바로 넘긴다. */
        static const utf8* findIcon( const utf8* pTitle );
        /** @brief "###제목" 입니다. 이름으로 창을 찾는 ImGui 호출에 넘긴다(보이는 이름과 무관하게 같은 창). */
        static EditorWindowName makeWindowID( const utf8* pTitle );
    };

    /** @brief 창 이름 표 한 벌입니다. */
    REFLECT()
    struct EditorPanelTitleTable
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Panel and popup windows" )
        vector<EditorPanelTitles> _listPanel;
    };

    /**
     * @class EditorPanelTitleCache
     * @brief 읽은 표와 지금 언어로 푼 이름 · 아이콘 글리프입니다. 패널 관리자(`EditorPanelCollectionSubsystem::getTitleCache`)가 든다.
     */
    class EditorPanelTitleCache
    {
    public:
        /** @brief 창 하나의 보이는 글입니다. 표를 읽을 때 한 번 지어 둔다 — 패널마다 프레임마다 아이콘 표를 찾거나 글을 잇지 않는다. */
        struct ShownTitle
        {
            string _title;      ///< 표의 `_title`(창 ID)
            string _shownLabel; ///< "아이콘  지금 언어로 푼 이름"(아이콘 이름이 비었으면 이름만)
            string _iconGlyph;  ///< 아이콘 글리프(UTF-8). 아이콘 이름이 비었으면 빈 글이다
        };

        /** @brief 제목 @p pTitle 의 줄입니다. 표를 처음 묻거나 언어가 바뀌면 다시 읽는다. 줄이 없으면 오류를 한 번 남기고 nullptr 이다. */
        const ShownTitle* acquireRow( const utf8* pTitle );

    private:
        vector<ShownTitle> _listRow{};        ///< 제목 순(반으로 나눠 찾는다)
        vector<string>     _listReported{};   ///< 줄이 없다고 이미 알린 제목(프레임마다 같은 오류를 남기지 않는다)
        uint32             _revision{ 0 };    ///< 푼 때의 현지화 글 판
        bool               _bLoaded{ false }; ///< 표를 읽었다(실패해도 다시 읽지 않는다 — 오류는 한 번)
    };
} // namespace sw::editor
