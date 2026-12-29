/**
 * @file QuickSearchPopup.h
 * @brief 애셋 · 오브젝트 · 명령 · 창을 찾아 여는 검색 팝업입니다(Ctrl+P 의 Quick Open, Ctrl+Shift+P 의 Command Palette).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"
#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Shell/GUI/EditorPopup.h"
#include "Editor/Shell/Input/Model/EditorSearchItem.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 검색 팝업을 연 입구입니다. 제공자 순서와 결과 줄 모양이 갈린다. */
    ENUM()
    enum class QuickSearchMode : uint8
    {
        QuickOpen,      ///< 씬 오브젝트 · 에셋을 먼저, 명령 · 창을 뒤에(에셋 색인이 오기 전에는 명령 · 창을 섞지 않는다)
        CommandPalette, ///< 명령 · 창 · 씬 오브젝트 · 에셋 순서
    };

    /**
     * @class QuickSearchPopup
     * @brief 에디터의 검색 팝업 하나입니다. Quick Open 과 Command Palette 는 이 팝업의 두 입구(`QuickSearchMode`)다.
     * @details VS Code 의 Quick Open 과 명령 팔레트가 한 위젯인 것처럼 검색 칸 · 선택 · 에셋 색인 · 실행을 한 곳이 쥔다. 항목은 검색 제공자(`EditorSearchItem`)가 모은다.
     *          열린 채로 다른 입구를 누르면 그 입구로 다시 연다. 같은 입구를 다시 누르면 닫는다.
     *          커맨드를 직접 보관하지 않는다. 열릴 때마다 `EditorCommandSubsystem` 와 패널 목록과 활성 씬을 읽고, 에셋은 워커가 색인한다.
     *          팔레트에 커맨드를 더하려면 등록 줄(`SW_EDITOR_COMMAND`) 하나를 넣는다. 메뉴와 단축키에도 같이 나타난다.
     */
    REFLECT( DevReflect )
    class QuickSearchPopup : public EditorPopup
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 팝업 매니저에서 이 팝업을 찾는 id 입니다. */
        static constexpr const utf8* kPopupID = "QuickSearch";

        QuickSearchPopup();
        ~QuickSearchPopup() override = default;

        const utf8* getPopupID() const override { return kPopupID; }
        const utf8* getPopupTitle() const override { return _mode == QuickSearchMode::QuickOpen ? "Quick Open" : "Command Palette"; }

        /** @brief 명령 등록 줄이 가리키는 인자 없는 입구입니다(`editor.quickOpen` · `editor.commandPalette`). */
        template <QuickSearchMode TMode>
        static void toggleMode()
        {
            toggle( TMode );
        }
        static bool isOpen();
        /** @brief 팝업이 열려 있고 파일 목록(일 스레드)이 아직 안 왔으면 true 입니다. 자동화 시계 잡기 조건이 읽습니다(`QuickSearchPopup.cpp`). */
        static bool isIndexing();

    protected:
        void drawContent( bool& inoutbKeepOpen ) override;
        void onOpen() override;

    private:
        void rebuildIndex();
        void pollFileIndex();
        /** @brief Quick Open 의 결과 줄을 그립니다. 줄을 눌렀으면 그 줄을 고르고 true 를 반환합니다. 목록이 비면 색인 중인지에 따라 안내를 그립니다. */
        bool drawResults( const vector<const EditorSearchItem*>& listFiltered, bool bIndexOutstanding );
        /** @brief Command Palette 의 결과 줄(`[종류] 이름` 과 오른쪽 설명)을 그립니다. 줄을 눌렀거나 고른 줄에서 Enter 면 그 줄을 고르고 true 입니다. */
        bool drawPaletteResults( const vector<const EditorSearchItem*>& listFiltered, bool bIndexOutstanding, bool bEnterPressed, float32 overlayWidth );
        /** @brief 목록이 오기 전에 누른 Enter 를 기억했다가 목록이 오면 실행으로 바꿉니다. @p bExecute 에 이번 프레임의 실행 요청을 받아 최종 값을 반환합니다. */
        [[nodiscard]] bool resolvePendingExecute( int32 filteredCount, bool bIndexOutstanding, bool bExecute );
        /** @brief 후보 전체의 가장 넓은 종류 표시 폭입니다. 목록이나 글꼴 크기가 바뀔 때만 다시 잰다. */
        float32 updateWidestBadgeWidth();
        /** @brief @p mode 입구로 엽니다. 다른 입구로 열려 있으면 그 입구로 다시 엽니다. */
        static void open( QuickSearchMode mode );
        /** @brief 같은 입구로 열려 있으면 닫고, 아니면 @p mode 입구로 엽니다. */
        static void toggle( QuickSearchMode mode );
        /**
         * @brief 결과 줄의 종류 표시(`[Material]`) 열 폭입니다. 두 목록의 배지와 에셋 종류 등록 표 전부의 가장 넓은 폭이다(지금 글꼴, ImGui 프레임 안에서).
         * @details 파일 색인은 일 스레드에서 늦게 와서 온 에셋만 재면 첫 글자를 칠 즈음 이름 열이 한 번 밀린다. 색인과 무관하게 같은 값이어야 한다(자체 테스트 `quickOpen.columnIgnoresTheIndex`).
         */
        FUNCTION( TestCallable )
        static float32 measureBadgeColumn( const vector<EditorSearchItem>& listItem, const vector<EditorSearchItem>& listTailItem );

    private:
        vector<EditorSearchItem>                _listItem;     ///< 먼저 거르는 항목(Quick Open: 씬 오브젝트 · 에셋, Command Palette: 명령 · 창 · 씬 오브젝트 · 에셋). 에셋은 색인이 오면 붙는다
        vector<EditorSearchItem>                _listTailItem; ///< Quick Open 의 명령 · 창(색인이 온 뒤에만 거른다). Command Palette 에서는 비어 있다
        EditorAssetIndexJob                     _fileIndexJob;
        fixed_string<constant::buffer::kMax128> _searchBuffer;
        ListSelection                           _selectedIndex;
        EditorListScrollFollow                  _scrollFollow;       ///< 고른 줄이 바뀐 프레임에만 그 줄로 스크롤한다(그 사이 휠 스크롤을 되돌리지 않는다)
        vector<const EditorSearchItem*>         _listFiltered;       ///< 지난 거르기 결과(`_listItem` · `_listTailItem` 을 가리킨다). 검색어 · 항목 · 꼬리 포함이 같으면 다시 거르지 않는다
        string                                  _filteredPattern;    ///< `_listFiltered` 를 거른 검색어
        uint32                                  _itemGeneration;     ///< 항목 목록을 바꿀 때마다 올린다(다시 짓기 · 색인 도착 — 포인터가 낡는다)
        uint32                                  _filteredGeneration; ///< `_listFiltered` 를 거른 때의 `_itemGeneration`
        float32                                 _widestBadgeWidth;   ///< 나올 수 있는 배지 전부(`_listItem` · `_listTailItem` · 에셋 종류 등록 표)의 가장 넓은 폭. 색인이 늦게 와도 그대로다
        float32                                 _badgeFontSize;      ///< `_widestBadgeWidth` 를 잰 글꼴 크기. 0 이면 다시 잰다
        QuickSearchMode                         _mode;               ///< 연 입구
        uint8                                   _bJustOpened;
        uint8                                   _bExecuteWhenIndexed : 1; ///< 파일 목록이 오기 전에 Enter 를 눌렀다. 목록이 오면 첫 줄을 연다
        uint8                                   _bFilteredWithTail   : 1; ///< `_listFiltered` 에 `_listTailItem` 을 넣었다(색인이 온 뒤)
    };
} // namespace sw::editor
