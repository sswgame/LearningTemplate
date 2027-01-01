/**
 * @file EditorPanelTitles.h
 * @brief 패널 창의 보이는 이름 · 툴팁 · 아이콘과 ImGui 창 이름입니다. 원문은 패널의 등록 줄(`SW_EDITOR_PANEL`)이다.
 * @details 등록 이름(`EditorPanel::getPanelTitle`)은 창 ID 이고 도킹 배치 · 포커스 · 테스트가 그 이름으로 창을 찾는다 — 언어와 무관하게 고정한다.
 *          보이는 이름은 그 글을 지금 언어로 푼 것이고, ImGui 창 이름은 "아이콘  보이는 이름###등록 이름" 이다(언리얼 탭의 표시 이름 · 탭 ID 와 같은 나눔).
 *          탭 · 제목 막대 · Panel 메뉴 · Assets 메뉴 · 패널의 빈 상태 그림이 모두 여기서 읽는다(언리얼 탭 스포너의 아이콘 · 유니티 `titleContent` 자리).
 *          창을 이름으로 찾는 곳(`FindWindowByName` · `SetWindowFocus` · `DockBuilderDockWindow`)은 `makeWindowID` 를 넘긴다 — ImGui 는 "###" 뒤만 해시한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/StringBuilder.h"

namespace sw::editor
{
    /** @brief ImGui 창 이름입니다(자기 버퍼를 든 값 — 호출 인자로 바로 넘긴다). "###" 뒤가 창 ID 라 자르지 않고 늘어난다. */
    using EditorWindowName = StringBuilder<constant::buffer::kMax256>;

    /** @brief 등록 이름으로 창 이름 · 툴팁 · 아이콘을 냅니다. */
    struct SW_EDITOR_API EditorPanelTitles
    {
        /** @brief "아이콘  보이는 이름###등록 이름" 입니다. 등록되지 않은 이름이면 그 이름을 그대로 보인다. 메뉴 항목의 이름표로도 쓴다. */
        static EditorWindowName makeWindowName( const utf8* pTitle );
        /** @brief "###등록 이름" 입니다. 이름으로 창을 찾는 ImGui 호출에 넘긴다(보이는 이름과 무관하게 같은 창). */
        static EditorWindowName makeWindowID( const utf8* pTitle );
        /** @brief 무엇을 하는 창인지 한 문장(지금 언어)입니다. 등록되지 않은 이름이면 빈 글이다. 언어가 바뀌기 전까지 유효하다 — 그리는 호출에 바로 넘긴다. */
        static const utf8* getTooltip( const utf8* pTitle );
        /** @brief 아이콘 글리프입니다(패널의 빈 상태에 크게 그린다). 등록되지 않은 이름이면 nullptr 입니다. 유효 범위는 `getTooltip` 과 같다. */
        static const utf8* findIcon( const utf8* pTitle );
    };

    /**
     * @class EditorPanelTitleCache
     * @brief 등록 줄의 글을 지금 언어로 푼 것입니다. 패널 관리자(`EditorPanelCollectionSubsystem::getTitleCache`)가 든다.
     */
    class EditorPanelTitleCache
    {
    public:
        /** @brief 창 하나의 보이는 글입니다. 한 번 지어 둔다 — 패널마다 프레임마다 아이콘 표를 찾거나 글을 잇지 않는다. */
        struct ShownTitle
        {
            string _title;      ///< 등록 이름(창 ID)
            string _shownLabel; ///< "아이콘  지금 언어로 푼 이름"
            string _tooltip;    ///< 지금 언어로 푼 툴팁
            string _iconGlyph;  ///< 아이콘 글리프(UTF-8)
        };

        /** @brief 등록 이름 @p pTitle 의 글입니다. 패널 등록이나 언어가 바뀌었으면 다시 짓는다. 등록되지 않은 이름이면 nullptr 이다. */
        const ShownTitle* loadRow( const utf8* pTitle );

    private:
        vector<ShownTitle> _listRow{};                                         ///< 등록 이름 순(반으로 나눠 찾는다)
        uint32             _generation{ constant::InvalidIndex::kUint32 };     ///< 지은 때의 패널 등록 세대
        uint32             _localeRevision{ constant::InvalidIndex::kUint32 }; ///< 지은 때의 현지화 글 판
    };
} // namespace sw::editor
