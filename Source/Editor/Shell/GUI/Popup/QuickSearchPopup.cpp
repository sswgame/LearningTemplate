#include "pch.h"

#include "Editor/Shell/GUI/Popup/QuickSearchPopup.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief 결과 줄 하나의 배치입니다(줄 왼쪽 위 기준 픽셀). */
        struct QuickSearchRowLayout
        {
            float32 _badgeX{ 0.0f };         ///< 종류 표시(`[Material]`)의 x
            float32 _titleX{ 0.0f };         ///< 이름의 x
            float32 _titleClipRight{ 0.0f }; ///< 이름을 자르는 오른쪽 끝 — 경로 열 앞
            float32 _detailX{ 0.0f };        ///< 경로의 x
            float32 _rowHeight{ 0.0f };      ///< 줄 높이
            float32 _textOffsetY{ 0.0f };    ///< 글자를 줄 가운데에 놓는 y
        };

        struct QuickSearchPopupInternal
        {
            static constexpr float32 kSelectedItemRounding = 4.0f;

            static constexpr float32 kRowHeightScale       = 1.5f;  ///< 줄 높이 = 프레임 높이 × 이것
            static constexpr float32 kDetailColumnPosition = 0.55f; ///< 경로 열 = 이름 열 뒤 남은 폭의 이 비율 지점
            static constexpr float32 kQuickOpenColumns     = 83.0f; ///< Quick Open 창 폭(글자 칸)
            static constexpr float32 kQuickOpenRows        = 21.0f; ///< Quick Open 창 높이(줄)
            static constexpr float32 kPaletteColumns       = 77.0f; ///< Command Palette 창 폭(글자 칸)
            static constexpr float32 kPaletteRows          = 19.0f; ///< Command Palette 창 높이(줄)
            static constexpr float32 kPaletteDetailColumns = 24.0f; ///< Command Palette 오른쪽 끝의 설명 열이 차지하는 글자 칸 수

            /**
             * @brief 결과 줄의 열 위치를 글자 크기 · 배율에서 정합니다.
             * @details 열 위치를 고정하면(이름 x 95, 경로 x 300, 줄 높이 34) 글자 크기와 UI 배율을 따라가지 못해 `[GameObject]` 와 이름이 겹쳐
             *          `[GameObjectGameCamera` 처럼 보이고, 긴 에셋 이름이 경로 글과 겹친다.
             * @param availWidth 줄 폭
             * @param widestBadgeWidth 이번 목록의 종류 표시 가운데 가장 넓은 글의 폭
             * @param frameHeight `ImGui::GetFrameHeight()` — 줄 높이는 그 1.5 배
             * @param textHeight 글자 줄 높이
             * @param spacing 열 사이 여백(`ItemSpacing.x`)
             */
            static QuickSearchRowLayout makeRowLayout( float32 availWidth, float32 widestBadgeWidth, float32 frameHeight, float32 textHeight, float32 spacing )
            {
                QuickSearchRowLayout layout{};
                layout._badgeX         = spacing;
                layout._titleX         = layout._badgeX + widestBadgeWidth + spacing * 2.0f;
                const float32 rest     = MathUtil::max( 0.0f, availWidth - layout._titleX );
                layout._detailX        = layout._titleX + rest * kDetailColumnPosition;
                layout._titleClipRight = layout._detailX - spacing;
                layout._rowHeight      = frameHeight * kRowHeightScale;
                layout._textOffsetY    = MathUtil::max( 0.0f, ( layout._rowHeight - textHeight ) * 0.5f );
                return layout;
            }

            /** @brief 배지 색 — 파일 항목은 콘텐츠 브라우저와 같은 종류 색(애셋 종류 등록)이다. */
            static Color getCategoryColor( const EditorSearchItem& item )
            {
                if ( item._source == EditorSearchSource::GameObject )
                    return SW_THEME_COLOR( "Base", "Highlight" );
                if ( item._source == EditorSearchSource::Asset )
                    return EditorThemeUtil::getAssetTypeColor( item._type );
                return SW_THEME_COLOR( "Base", "TextMuted" ); // 명령 · 창은 중립 회색(강조색은 데이터에만)
            }

            /** @brief 목록의 가장 넓은 종류 표시 폭을 @p inoutWidest 에 모읍니다. 같은 종류가 이어지면 한 번만 잰다. */
            static void measureBadge( const utf8* pCategory, float32& inoutWidest )
            {
                fixed_string<constant::buffer::kMax32> badge;
                formatstring( badge, "[%#]", pCategory );
                inoutWidest = MathUtil::max( inoutWidest, ImGui::CalcTextSize( badge.c_str() ).x );
            }

            static void measureWidestBadge( const vector<EditorSearchItem>& listItem, float32& inoutWidest )
            {
                const string* pMeasuredCategory{ nullptr };
                for ( const EditorSearchItem& item : listItem )
                {
                    if ( pMeasuredCategory != nullptr && *pMeasuredCategory == item._category )
                        continue;
                    pMeasuredCategory = &item._category;
                    measureBadge( item._category.c_str(), inoutWidest );
                }
            }

            /** @brief 에셋 종류 전부의 배지를 잽니다 — 파일 색인은 일 스레드에서 늦게 와서, 온 것만 재면 첫 글자를 칠 즈음 이름 열이 한 번 밀린다. */
            static void measureAssetTypeBadges( float32& inoutWidest )
            {
                for ( uint32 typeIndex = 0; typeIndex < EditorAssetTypeRegistry::getTypeCount(); ++typeIndex )
                {
                    measureBadge( EditorAssetTypeRegistry::getTypeAt( typeIndex )._pDisplayName, inoutWidest );
                }
            }

            /**
             * @brief 결과 줄 하나를 그립니다 — 선택 배경, 종류 배지, 제목, 설명. 긴 이름은 경로 열 앞에서, 긴 경로는 줄 끝에서 자른다.
             * @return 줄을 눌렀으면 true 입니다.
             */
            static bool drawRow( const EditorSearchItem& item, bool bSelected, const QuickSearchRowLayout& layout )
            {
                ImVec2        cursor    = ImGui::GetCursorScreenPos();
                ImDrawList*   pDrawList = ImGui::GetWindowDrawList();
                const float32 availW    = ImGui::GetContentRegionAvail().x;
                const float32 itemH     = layout._rowHeight;
                const float32 textY     = cursor.y + layout._textOffsetY;

                if ( bSelected )
                {
                    pDrawList->AddRectFilled( cursor, ImVec2( cursor.x + availW, cursor.y + itemH ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "SelectionBg" ) ), kSelectedItemRounding );
                    pDrawList->AddRect( cursor, ImVec2( cursor.x + availW, cursor.y + itemH ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Accent" ) ), kSelectedItemRounding );
                }

                const Color                            categoryColor = getCategoryColor( item );
                fixed_string<constant::buffer::kMax32> badge;
                formatstring( badge, "[%#]", item._category.c_str() );

                pDrawList->AddText( ImVec2( cursor.x + layout._badgeX, textY ), EditorColorUtil::toImU32( categoryColor ), badge.c_str() );

                pDrawList->PushClipRect( ImVec2( cursor.x + layout._titleX, cursor.y ), ImVec2( cursor.x + layout._titleClipRight, cursor.y + itemH ), true );
                pDrawList->AddText( ImVec2( cursor.x + layout._titleX, textY ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ), item._title.c_str() );
                pDrawList->PopClipRect();

                pDrawList->PushClipRect( ImVec2( cursor.x + layout._detailX, cursor.y ), ImVec2( cursor.x + availW, cursor.y + itemH ), true );
                pDrawList->AddText( ImVec2( cursor.x + layout._detailX, textY ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextMuted" ) ), item._detail.c_str() );
                pDrawList->PopClipRect();

                const bool bPressed = ImGui::InvisibleButton( "##itemBtn", ImVec2( availW, itemH ) );
                drawResultTooltip( item );
                return bPressed;
            }

            /** @brief 방금 그린 결과 줄의 툴팁입니다 — 잘린 설명 전체와, 명령이면 지금 단축키를 보인다. */
            static void drawResultTooltip( const EditorSearchItem& item )
            {
                const bool bCommand = item._source == EditorSearchSource::Command;
                EditorWidgets::drawTooltip( item._detail.c_str(), bCommand ? EditorButtonShortcut::ofCommand( item._key.c_str() ) : EditorButtonShortcut{} );
            }

            /**
             * @brief 걸러 낸 결과를 가상 목록으로 그립니다. 열 배치는 @p makeLayout 이 구역 안에서 한 번만 정하고, 줄 모양은 @p drawRow(항목, 골랐나, 배치)가 그리며 눌렀으면 true 를 돌려준다.
             *        두 입구(Quick Open · 팔레트)가 함께 쓴다.
             * @return 줄을 눌렀으면 true 입니다(그 줄을 고른다).
             */
            template <typename TMakeLayout, typename TDrawRow>
            static bool drawResultList( const EditorChrome::SectionDesc& resultsDesc, const vector<const EditorSearchItem*>& listFiltered, bool bIndexOutstanding, ListSelection& inoutSelection,
                                        EditorListScrollFollow& inoutScrollFollow, TMakeLayout&& makeLayout, TDrawRow&& drawRow )
            {
                bool bClicked = false;
                if ( const ScopedEditorChild results = EditorChrome::beginSection( resultsDesc ) )
                {
                    const auto        layout = makeLayout();                                    // 줄마다 ImGui 크기 질의 · 글 폭 재기를 되풀이하지 않는다
                    EditorVirtualList virtualList( static_cast<int32>( listFiltered.size() ) ); // 후보 전부(에셋 수천)에서 보이는 줄만 그린다
                    virtualList.includeItemByIndex( inoutSelection.get() );                     // 키로 고른 줄은 화면 밖이어도 그려 그 자리로 스크롤한다(Enter 가 그 줄을 실행한다)
                    while ( virtualList.step() )
                    {
                        for ( int32 itemIndex = virtualList.getBegin(); itemIndex < virtualList.getEnd(); ++itemIndex )
                        {
                            const bool           bSelected = inoutSelection.isSelected( itemIndex );
                            const ScopedEditorID idScope( itemIndex );
                            if ( drawRow( *listFiltered[static_cast<size_t>( itemIndex )], bSelected, layout ) )
                            {
                                inoutSelection.select( itemIndex );
                                bClicked = true;
                            }
                            if ( bSelected && inoutScrollFollow.takeScrollTo( itemIndex ) )
                                ImGui::SetScrollHereY( 0.5f );
                        }
                    }
                    if ( listFiltered.empty() )
                        EditorWidgets::drawEmptyHint( bIndexOutstanding ? SW_LOCKEY( "EdCommon", "QuickOpenIndexing" ) : SW_LOCKEY( "EdCommon", "QuickOpenNoMatches" ) );
                }
                return bClicked;
            }

            /**
             * @brief 파일 목록이 올 때까지 시나리오 시계를 잡습니다.
             * @details 파일 목록은 벽시계로 도는 일 스레드가 모은다. 시나리오가 프레임 수 예산으로 기다리면 프레임이 빠른 백엔드(DX11)가 목록이 오기 전에 예산을 다 쓴다.
             *          그래서 Quick Open 을 쓰는 모든 시나리오가 프레임 속도와 상관없이 같은 프레임에 문서를 연다.
             */
            static AutomationReadiness getIndexingReadiness()
            {
                return QuickSearchPopup::isIndexing() ? AutomationReadiness::waiting( 0, "Quick Open is indexing files" ) : AutomationReadiness::ready();
            }

            static void close()
            {
                EditorSubsystem::getInEditorScope<EditorPopupSubsystem>().closePopup( QuickSearchPopup::kPopupID );
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorPopupRegistration, QuickSearchPopup, { QuickSearchPopup::kPopupID, 100 }, &EditorExtensionRegistration::makeExtension<QuickSearchPopup> );
    SW_STATIC_REGISTRATION( AutomationBlocker, quickLauncherIndexing, "QuickSearchIndexing", &QuickSearchPopupInternal::getIndexingReadiness, AutomationBlockScope::Clock );

    QuickSearchPopup::QuickSearchPopup()
        : _listItem{}
        , _listTailItem{}
        , _fileIndexJob{}
        , _searchBuffer{}
        , _itemGeneration{ 1 }
        , _selectedIndex{}
        , _scrollFollow{}
        , _listFiltered{}
        , _filteredPattern{}
        , _filteredGeneration{ 0 }
        , _widestBadgeWidth{ 0.0f }
        , _badgeFontSize{ 0.0f }
        , _mode{ QuickSearchMode::QuickOpen }
        , _bJustOpened{ SW_FALSE }
        , _bExecuteWhenIndexed{ SW_FALSE }
        , _bFilteredWithTail{ SW_FALSE }
    {
    }

    void QuickSearchPopup::open( QuickSearchMode mode )
    {
        QuickSearchPopup* pPopup = EditorSubsystem::getInEditorScope<EditorPopupSubsystem>().findPopup<QuickSearchPopup>( kPopupID );
        if ( pPopup == nullptr )
            return;
        // 다른 입구로 열려 있으면 닫았다 다시 열어 제공자 순서 · 검색 칸을 그 입구로 새로 맞춘다(VS Code 의 Ctrl+P 에서 Ctrl+Shift+P).
        if ( pPopup->_mode != mode )
            pPopup->EditorPopup::close();
        pPopup->_mode = mode;
        pPopup->EditorPopup::open();
    }

    void QuickSearchPopup::toggle( QuickSearchMode mode )
    {
        QuickSearchPopup* pPopup      = EditorSubsystem::getInEditorScope<EditorPopupSubsystem>().findPopup<QuickSearchPopup>( kPopupID );
        const bool        bOpenInMode = pPopup != nullptr && pPopup->EditorPopup::isOpen() && pPopup->_mode == mode;
        if ( bOpenInMode )
            pPopup->EditorPopup::close();
        else
            open( mode );
    }

    bool QuickSearchPopup::isOpen()
    {
        return EditorSubsystem::getInEditorScope<EditorPopupSubsystem>().isPopupOpen( kPopupID );
    }

    bool QuickSearchPopup::isIndexing()
    {
        EditorPopupSubsystem&   popups = EditorSubsystem::getInEditorScope<EditorPopupSubsystem>();
        const QuickSearchPopup* pPopup = popups.findPopup<QuickSearchPopup>( kPopupID );
        return pPopup != nullptr && popups.isPopupOpen( kPopupID ) && pPopup->_fileIndexJob.isPending();
    }

    void QuickSearchPopup::onOpen()
    {
        _bJustOpened = SW_TRUE;
        _selectedIndex.select( 0 );
        _scrollFollow.reset();
        _bExecuteWhenIndexed = SW_FALSE;
        _searchBuffer.clear();
        rebuildIndex();
    }

    void QuickSearchPopup::rebuildIndex()
    {
        // 입구마다 제공자 순서만 다르다. Quick Open: 씬 오브젝트 → 에셋(색인이 오면 붙는다) → 명령. Command Palette: 명령 → 씬 오브젝트 → 에셋. 창 열기는 명령이다(`SW_EDITOR_PANEL`).
        _listItem.clear();
        _listTailItem.clear();
        ++_itemGeneration;
        if ( _mode == QuickSearchMode::QuickOpen )
        {
            EditorSearchItem::appendGameObjects( _listItem );
            EditorSearchItem::appendCommands( _listTailItem );
        }
        else
        {
            EditorSearchItem::appendCommands( _listItem );
            EditorSearchItem::appendGameObjects( _listItem );
        }
        _badgeFontSize = 0.0f;
        _fileIndexJob.request();
    }

    void QuickSearchPopup::pollFileIndex()
    {
        vector<EditorAssetIndexEntry> listFileEntry;
        if ( _fileIndexJob.take( listFileEntry ) != AsyncLoadState::Ready )
            return;
        EditorSearchItem::appendAssets( listFileEntry, _listItem ); // 배지 폭은 그대로다 — 에셋 종류는 미리 다 쟀다(`updateWidestBadgeWidth`)
        ++_itemGeneration;                                          // 더하며 옮긴 항목을 가리키던 거르기 결과는 낡았다
    }

    float32 QuickSearchPopup::updateWidestBadgeWidth()
    {
        const float32 fontSize = ImGui::GetFontSize();
        if ( _badgeFontSize == fontSize )
            return _widestBadgeWidth;
        _badgeFontSize    = fontSize;
        _widestBadgeWidth = measureBadgeColumn( _listItem, _listTailItem );
        return _widestBadgeWidth;
    }

    float32 QuickSearchPopup::measureBadgeColumn( const vector<EditorSearchItem>& listItem, const vector<EditorSearchItem>& listTailItem )
    {
        float32 widest = 0.0f;
        QuickSearchPopupInternal::measureWidestBadge( listItem, widest );
        QuickSearchPopupInternal::measureWidestBadge( listTailItem, widest );
        QuickSearchPopupInternal::measureAssetTypeBadges( widest );
        return widest;
    }

    bool QuickSearchPopup::drawResults( const vector<const EditorSearchItem*>& listFiltered, bool bIndexOutstanding )
    {
        using Internal = QuickSearchPopupInternal;
        editor::EditorChrome::SectionDesc resultsDesc{};
        resultsDesc._pID = "##qlResults";
        return Internal::drawResultList(
            resultsDesc, listFiltered, bIndexOutstanding, _selectedIndex, _scrollFollow,
            [this]
        {
            // 열 위치는 후보 전체의 가장 넓은 종류 표시와 글자 크기에서 정한다 — 걸러 낸 결과로 재면 칠 때마다 이름 열이 좌우로 움직인다
            // (VS Code Quick Open · 언리얼 팔레트도 열을 입력과 무관하게 고정). 고정 x 는 배율 · 글꼴이 바뀌면 겹친다.
            return Internal::makeRowLayout( ImGui::GetContentRegionAvail().x, updateWidestBadgeWidth(), ImGui::GetFrameHeight(), ImGui::GetTextLineHeight(), ImGui::GetStyle().ItemSpacing.x );
        },
            []( const EditorSearchItem& item, bool bSelected, const QuickSearchRowLayout& layout )
        { return Internal::drawRow( item, bSelected, layout ); } );
    }

    bool QuickSearchPopup::drawPaletteResults( const vector<const EditorSearchItem*>& listFiltered, bool bIndexOutstanding, bool bEnterPressed, float32 overlayWidth )
    {
        editor::EditorChrome::SectionDesc resultsDesc{};
        resultsDesc._pID   = "##PaletteResults";
        resultsDesc._flags = editor::EditorSectionFlags::Border;
        return QuickSearchPopupInternal::drawResultList(
            resultsDesc, listFiltered, bIndexOutstanding, _selectedIndex, _scrollFollow,
            [overlayWidth]
        { return overlayWidth - QuickSearchPopupInternal::kPaletteDetailColumns * ImGui::CalcTextSize( "0" ).x; },
            [bEnterPressed]( const EditorSearchItem& item, bool bSelected, float32 detailX )
        {
            fixed_string<constant::buffer::kMax256> labelBuffer;
            formatstring( labelBuffer, "[%#] %#", item._category.c_str(), item._title.c_str() );
            const bool bEnterOnSelected = bSelected && bEnterPressed;
            const bool bChosen          = EditorWidgets::drawSelectable( { labelBuffer.c_str(), bSelected } ) || bEnterOnSelected;
            QuickSearchPopupInternal::drawResultTooltip( item );
            if ( item._detail.empty() == false )
            {
                ImGui::SameLine();
                ImGui::SetCursorPosX( detailX );
                ImGui::TextDisabled( "%s", item._detail.c_str() );
            }
            return bChosen;
        } );
    }

    bool QuickSearchPopup::resolvePendingExecute( int32 filteredCount, bool bIndexOutstanding, bool bExecute )
    {
        // 이름을 치고 바로 Enter 를 누르면 파일 목록(일 스레드)이 아직 안 왔을 수 있다 — 그때는 목록이 오는 대로 연다.
        // 목록이 비면 `updateListSelection` 이 Enter 를 보지 않으므로 키를 직접 본다.
        const bool bEnterPressed         = EditorInputGUI::wasEditKeyPressed( EditorEditKey::Enter ); // 글을 치는 동안 듣는 편집 키(입력 맵 밖)
        const bool bExecuteAfterIndexing = bEnterPressed && filteredCount == 0 && bIndexOutstanding;
        if ( bExecuteAfterIndexing )
            _bExecuteWhenIndexed = SW_TRUE;
        if ( _bExecuteWhenIndexed && filteredCount > 0 )
        {
            _bExecuteWhenIndexed = SW_FALSE;
            bExecute             = true;
        }
        if ( _bExecuteWhenIndexed && bIndexOutstanding == false )
            _bExecuteWhenIndexed = SW_FALSE; // 목록이 왔는데도 맞는 것이 없다
        return bExecute;
    }

    void QuickSearchPopup::drawContent( bool& inoutbKeepOpen )
    {
        // 파일 목록이 아직 안 왔는지는 꺼내기 전에 한 번 읽고, 이 프레임은 그 값만 쓴다. 꺼낸 뒤에 다시 물으면 그 사이 워커가 끝낸 결과가
        // "대기 아님 · 목록 비어 있음" 으로 보여 미뤄 둔 Enter 를 버린다(결과는 다음 프레임에야 꺼낸다).
        const bool bIndexOutstanding = _fileIndexJob.isPending();
        pollFileIndex();

        // 입구마다 겉모양(크기 · 안내 글 · 결과 줄)이 갈린다. 검색 · 선택 · 색인 · 실행은 하나다.
        const bool                              bQuickOpen = _mode == QuickSearchMode::QuickOpen;
        editor::EditorChrome::SearchOverlayDesc overlayDesc{};
        overlayDesc._pID          = bQuickOpen ? "##QuickSearchOverlay" : "##CommandPalette";
        overlayDesc._pOpen        = &inoutbKeepOpen;
        overlayDesc._size         = bQuickOpen ? EditorTextExtent::ofText( QuickSearchPopupInternal::kQuickOpenColumns, QuickSearchPopupInternal::kQuickOpenRows )
                                               : EditorTextExtent::ofText( QuickSearchPopupInternal::kPaletteColumns, QuickSearchPopupInternal::kPaletteRows );
        overlayDesc._pFocusOnOpen = &_bJustOpened;

        bool                                   bVisible      = false;
        bool                                   bExecute      = false;
        int32                                  filteredCount = 0;
        const vector<const EditorSearchItem*>& listFiltered  = _listFiltered;
        if ( const ScopedEditorChrome overlay = EditorChrome::beginSearchOverlay( overlayDesc ) )
        {
            bVisible = true;
            if ( bQuickOpen )
                EditorWidgets::drawSearchField( "##qlSearch", _searchBuffer, SW_LOCKEY( "EdCommon", "QuickOpenHint" ), EditorWidth::fill(), true );
            else
                EditorWidgets::drawSearchField( "##PaletteSearch", _searchBuffer, SW_LOCKEY( "EdCommon", "CommandPaletteHint" ), EditorWidth::fill(), false );

            // 에셋 색인이 오기 전에는 Quick Open 의 명령을 섞지 않는다. 파일 이름을 치고 바로 누른 Enter 가 명령을 실행하지 않고 색인을 기다린다(`resolvePendingExecute`).
            // 후보는 에셋 전부(수천)라 검색어 · 항목 · 꼬리 포함이 바뀐 프레임에만 다시 거른다(VS Code Quick Open 도 입력이 바뀔 때만 거른다).
            const bool bWithTail = bIndexOutstanding == false;
            const bool bStale    = _filteredGeneration != _itemGeneration || ( _bFilteredWithTail == SW_TRUE ) != bWithTail || string_view( _filteredPattern ) != _searchBuffer.view();
            if ( bStale )
            {
                if ( bWithTail )
                    EditorSearchItem::filter( { &_listItem, &_listTailItem }, _searchBuffer.view(), _listFiltered );
                else
                    EditorSearchItem::filter( { &_listItem }, _searchBuffer.view(), _listFiltered );
                _filteredPattern    = _searchBuffer.toString();
                _filteredGeneration = _itemGeneration;
                _bFilteredWithTail  = bWithTail ? SW_TRUE : SW_FALSE;
                _scrollFollow.reset(); // 목록이 바뀌었다 — 휠로 내려 둔 자리에서 고른 줄(Enter 가 열 줄)이 안 보일 수 있다
            }

            filteredCount            = static_cast<int32>( listFiltered.size() );
            const bool bEnterPressed = EditorWidgets::updateListSelection( _selectedIndex, filteredCount, bQuickOpen == false );

            ImGui::Separator();

            if ( bQuickOpen )
                bExecute = drawResults( listFiltered, bIndexOutstanding ) || bEnterPressed;
            else
                bExecute = drawPaletteResults( listFiltered, bIndexOutstanding, bEnterPressed, EditorChrome::resolveTextExtent( overlayDesc._size )._x );
        }
        if ( bVisible == false )
        {
            QuickSearchPopupInternal::close();
            return;
        }

        bExecute                        = resolvePendingExecute( filteredCount, bIndexOutstanding, bExecute );
        const bool bExecuteSelectedItem = bExecute && filteredCount > 0 && _selectedIndex.isActiveInRange( static_cast<size_t>( filteredCount ) );
        if ( bExecuteSelectedItem )
        {
            const EditorSearchItem* pTarget = listFiltered[static_cast<size_t>( _selectedIndex.get() )];
            if ( pTarget != nullptr )
            {
                const EditorSearchItem item = *pTarget; // 실행이 목록을 다시 만들 수 있다 — 사본으로 부른다
                QuickSearchPopupInternal::close();
                EditorSearchItem::execute( item );
                return;
            }
            QuickSearchPopupInternal::close();
        }
    }
} // namespace sw::editor
