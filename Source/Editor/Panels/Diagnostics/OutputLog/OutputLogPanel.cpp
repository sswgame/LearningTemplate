#include "pch.h"

#include "Editor/Panels/Diagnostics/OutputLog/OutputLogPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/LogRecord.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Panels/Diagnostics/OutputLog/Model/OutputLogViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorFontSetup.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Framework/LogCheck.h"
#include "Framework/TestCaseRegistration.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct OutputLogPanelInternal
        {
            static constexpr int32 kFocusPreviousItem = -1; ///< `ImGui::SetKeyboardFocusHere` 의 자리 — 바로 앞 위젯

            // 테마 토큰에서 고른다 — 고정 밝은 회색은 라이트 테마에서 바탕에 묻혔다. 신호색은 오류 · 경고에만.
            static const Color& getLevelColor( LogLevel level )
            {
                switch ( level )
                {
                    case LogLevel::Error:
                        return SW_THEME_COLOR( "Signal", "Error" );
                    case LogLevel::Warning:
                        return SW_THEME_COLOR( "Signal", "Warning" );
                    case LogLevel::Trace:
                        return SW_THEME_COLOR( "Base", "TextMuted" );
                    case LogLevel::Info:
                    case LogLevel::Count:
                        return SW_THEME_COLOR( "Base", "Text" );
                }
            }

            /** @brief 로그 목록에서 레벨별 줄 수를 셉니다. */
            static OutputLogPanel::LevelCounts countLevels( const deque<OutputLogEntry>& entries )
            {
                OutputLogPanel::LevelCounts counts;
                for ( const OutputLogEntry& entry : entries )
                {
                    // 테스트가 선언한 줄은 오류 · 경고 수가 아니다(행은 흐리게 그린다)
                    if ( entry._bExpected == false && entry._level < LogLevel::Count )
                        ++counts[entry._level];
                }
                return counts;
            }

            /**
             * @brief 레벨 보기 토글 칩 하나("이름 (줄 수)")를 그립니다. @p pMark 가 있으면 시나리오용 레이블을 남깁니다.
             * @param pSignalColor 글자를 칠할 신호색(오류 · 경고가 있을 때만). nullptr 이면 본문 색이다 — 0 건 · 정보 줄은 신호가 아니다.
             */
            static void drawLevelChip( bool& bInOutEnabled, const utf8* pName, size_t count, const Color* pSignalColor, const utf8* pTooltip, const utf8* pMark )
            {
                fixed_string<constant::buffer::kMax32> label;
                formatTruncated( label, "%# (%#)", pName, static_cast<uint64>( count ) );
                bool bClicked = false;
                {
                    ScopedEditorStyle textColor;
                    if ( pSignalColor != nullptr )
                        textColor.push( EditorStyleColor{ ImGuiCol_Text, *pSignalColor } );
                    bClicked = EditorWidgets::drawInlineButton( { EditorButtonType::Chip, label.c_str(), bInOutEnabled } );
                }
                if ( bClicked )
                    bInOutEnabled = ( bInOutEnabled == false );
                if ( pMark != nullptr )
                    EditorAutomationTags::record( pMark );
                EditorWidgets::drawTooltip( pTooltip );
            }

            /** @brief 입력 줄의 Tab(자동완성) · ↑↓(기록)을 개발 콘솔로 처리합니다. 줄 사본에는 비밀 인자가 들 수 있어 다 쓰면 지운다. */
            static int32 onCommandLineEdit( ImGuiInputTextCallbackData* pData )
            {
                DevConsole* pConsole = static_cast<DevConsole*>( pData->UserData );
                if ( pConsole == nullptr )
                    return 0;
                if ( pData->EventFlag == ImGuiInputTextFlags_CallbackCompletion )
                {
                    string         line( pData->Buf, static_cast<size_t>( pData->BufTextLen ) );
                    vector<string> candidateList;
                    if ( pConsole->complete( line, candidateList ) )
                    {
                        pData->DeleteChars( 0, pData->BufTextLen );
                        pData->InsertChars( 0, line.c_str() );
                    }
                    StringUtil::wipeSecret( line );
                    if ( candidateList.size() > 1 )
                    {
                        string candidates;
                        for ( const string& candidate : candidateList )
                        {
                            candidates += candidate;
                            candidates += "  ";
                        }
                        SW_LOG_INFO_ID( "OutputLogPanel.Completions", "%#", candidates.c_str() );
                    }
                    return 0;
                }
                if ( pData->EventFlag == ImGuiInputTextFlags_CallbackHistory )
                {
                    string     line;
                    const bool bMoved = pData->EventKey == ImGuiKey_UpArrow ? pConsole->moveHistoryBack( line ) : pConsole->moveHistoryForward( line );
                    if ( bMoved )
                    {
                        pData->DeleteChars( 0, pData->BufTextLen );
                        pData->InsertChars( 0, line.c_str() );
                    }
                }
                return 0;
            }

            /** @brief 로그 행의 범주입니다 — id 의 영역(`LogEntry::getCategory`)이고, id 없는 줄은 모듈 태그입니다. 태그 팝업이 이것으로 거른다. */
            static string_view getEntryCategory( const LogEntry& entry )
            {
                const string_view category = entry.getCategory();
                return category.empty() ? string_view{ entry._tag } : category;
            }

            /** @brief 로그 행이 가리키는 소스 위치를 IDE 로 엽니다. 메시지 안의 위치를 먼저 씁니다. */
            static void openEntryInIDE( const LogEntry& entry )
            {
                EditorSourceLocation location;
                if ( EditorSourceLocation::tryGetLogEntryLocation( entry._message, entry._file, entry._line, location ) )
                    (void)EditorSourceLocation::openInIDE( location ); // 실패는 openInIDE 가 경고로 남긴다
            }

            /** @brief 이번 실행의 로그 파일(없으면 로그 폴더)을 파일 탐색기로 보입니다. */
            static void showLogFileInExplorer()
            {
                ILogBackend* pSink = Logger::getGlobalBackend();
                if ( pSink == nullptr || pSink->getLogFolderPath().empty() )
                {
                    SW_LOG_WARNING_ID( "OutputLogPanel.NoLogFileFolder", "No log file folder (the log sink writes no file)" );
                    return;
                }
                // 이번 실행의 파일은 백엔드만 안다 — 폴더의 "가장 새 파일" 은 같은 폴더를 쓰는 다른 프로세스의 것일 수 있다.
                const string logFilePath = pSink->getLogFilePath();
                (void)OutputLogViewModel::showInFileExplorer( logFilePath.empty() ? string( pSink->getLogFolderPath() ) : logFilePath );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( OutputLogPanel, OutputLogPanel::kPanelID, EditorPanelCategory::Core, OutputLog );
    SW_AUTOMATION_PANEL_WATCH( editorOutputLogVisibleRows, "Editor.OutputLogVisibleRows", "Rows the Output Log drew in the last frame (after its filters and Collapse)",
                               OutputLogPanel, &OutputLogPanel::getRowCount, Simulation );

    OutputLogPanel::OutputLogPanel()
        : _entries{}
        , _drawSnapshots{}
        , _tagCaches{}
        , _visibleList{}
        , _rows{}
        , _selection{}
        , _cachedFilter{}
        , _tagFilter{}
        , _cachedTagRevision{ 0 }
        , _entriesMutex{}
        , _pScenarioLogPolicy{}
        , _logListenerSubscription{}
        , _errorSerial{ 0 }
        , _entrySerial{ 0 }
        , _snapshotSerial{ 0 }
        , _seenErrorSerial{ 0 }
        , _snapshotGeneration{ 1 }
        , _tagCacheGeneration{ 0 }
        , _levelCountGeneration{ 0 }
        , _levelCounts{}
        , _visibleGeneration{ 1 }
        , _filterBuffer{}
        , _devConsole{}
        , _commandBuffer{}
        , _levelEnabledArray{}
        , _cachedLevelEnabledArray{}
        , _bHasNewLogs{ true }
        , _bAutoScroll{ SW_TRUE }
        , _bCollapse{ SW_FALSE }
        , _bClearOnPlay{ SW_FALSE }
        , _bErrorPause{ SW_FALSE }
        , _bScrollToEnd{ SW_TRUE }
        , _bWasStopped{ SW_TRUE }
        , _bRowsChanged{ SW_FALSE }
        , _bSelectDragging{ SW_FALSE }
    {
        _levelEnabledArray.fill( true );
        _cachedLevelEnabledArray.fill( true );
        // 세션이 없는 실행(자동화 실행기를 짓지 않은 구성 · 에디터 서비스 없이 세운 테스트)은 시나리오 선언이 없다 — 단위 테스트 선언만 본다.
        _pScenarioLogPolicy      = OutputLogViewModel::findScenarioLogPolicy();
        _logListenerSubscription = Logger::registerGlobalListener(
            SW_DELEGATE_METHOD( LogWrittenDelegate, &OutputLogPanel::onLogWritten, this ) );
    }

    OutputLogPanel::~OutputLogPanel()
    {
        _logListenerSubscription.reset(); // 멤버가 사라지기 전에 — 다른 스레드의 방송이 끝나기를 기다린다
    }

    void OutputLogPanel::updateFilteredEntries( const string& filterString )
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        const EditorListFilter filter{ filterString };

        _visibleList.clear();
        _visibleList.reserve( _drawSnapshots.size() );

        for ( const OutputLogEntry& entry : _drawSnapshots )
        {
            if ( entry._level >= LogLevel::Count || _levelEnabledArray[entry._level] == false )
                continue;

            if ( _tagFilter.isTagVisible( OutputLogPanelInternal::getEntryCategory( entry ) ) == false )
                continue;

            if ( filter.matchesAny( { entry._message, entry._tag, entry.getCategory(), entry._file } ) == false )
                continue;

            _visibleList.push_back( &entry );
        }

        OutputLogRows::populate( _visibleList, _bCollapse == SW_TRUE, _rows );
        _bRowsChanged      = SW_TRUE;
        _visibleGeneration = _snapshotGeneration;

        _cachedFilter            = filterString;
        _cachedTagRevision       = _tagFilter.getRevision();
        _cachedLevelEnabledArray = _levelEnabledArray;
    }

    void OutputLogPanel::drawContent()
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        updatePlayReactions();

        bool bNewLogs{ false };
        {
            ScopedLock<mutex> lock{ _entriesMutex };
            if ( _bHasNewLogs )
            {
                // 새 줄만 덧붙이고 넘친 앞줄을 뺀다. 통째로 다시 담으면 새 로그가 올 때마다 최대 2048 줄(글자열마다 할당)을 복사한다.
                const uint64 newCount = _entrySerial - _snapshotSerial;
                if ( newCount >= _entries.size() )
                {
                    _drawSnapshots.assign( _entries.begin(), _entries.end() );
                }
                else
                {
                    _drawSnapshots.insert( _drawSnapshots.end(), _entries.end() - static_cast<ptrdiff_t>( newCount ), _entries.end() );
                    while ( _drawSnapshots.size() > _entries.size() )
                    {
                        _drawSnapshots.pop_front();
                    }
                }
                _snapshotSerial = _entrySerial;
                ++_snapshotGeneration;
                bNewLogs     = true;
                _bHasNewLogs = false;
            }
        }
        // 복사본을 바꾼 그 자리에서 보이는 목록과 행을 다시 짓는다. 둘은 복사본 원소를 가리키는데, deque 를 키우거나 앞줄을 빼면
        // 옛 주소가 풀린다. 툴바(보이는 줄 복사)가 그 사이에 옛 포인터를 읽었다. 툴바가 바꾼 필터 · 레벨 · 접기는 아래에서 한 번 더 반영한다.
        if ( bNewLogs )
            updateFilteredEntries( _cachedFilter );

        const bool bCollapseBefore = _bCollapse == SW_TRUE;
        drawConsoleToolbar( bNewLogs );
        const bool bCollapseChanged = bCollapseBefore != ( _bCollapse == SW_TRUE );

        ImGui::Separator();

        const string filterString{ StringUtil::trim( _filterBuffer.c_str() ) };

        // 필터나 레벨 설정이 바뀌었거나 새 로그가 들어왔을 때만 다시 계산한다
        const bool bLevelChanged = _cachedLevelEnabledArray != _levelEnabledArray;

        const bool bFilterChanged = ( filterString != _cachedFilter ) || _cachedTagRevision != _tagFilter.getRevision();

        const bool bRefreshFilteredEntries = bFilterChanged || bLevelChanged || bCollapseChanged;
        if ( bRefreshFilteredEntries )
            updateFilteredEntries( filterString );

        drawLogList( bNewLogs );
    }

    void OutputLogPanel::drawConsoleToolbar( bool& bNewLogs )
    {
        _uiThread.assertHeld();                                 // 패널을 그리는 UI 스레드에서 불린다
        SW_ASSERT( _visibleGeneration == _snapshotGeneration ); // 옵션 메뉴의 보이는 줄 복사가 `_visibleList` 을 읽는다
        if ( _levelCountGeneration != _snapshotGeneration )
        {
            _levelCounts          = OutputLogPanelInternal::countLevels( _drawSnapshots ); // 최대 2048 줄 순회라 복사본이 바뀐 프레임에만 센다
            _levelCountGeneration = _snapshotGeneration;
        }
        const LevelCounts& counts = _levelCounts;

        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            drawToolbarToggles( bNewLogs );
            drawLevelChips( counts );
            drawToolbarCommands();
        }
    }

    void OutputLogPanel::drawToolbarToggles( bool& bNewLogs )
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Clear" ) } ) )
        {
            clearEntries();
            bNewLogs = false;
        }
        EditorAutomationTags::record( "console.clear" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "Clear" ) );

        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Chip, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Collapse" ), "Collapse" ), _bCollapse == SW_TRUE } ) )
            _bCollapse = _bCollapse == SW_TRUE ? SW_FALSE : SW_TRUE;
        EditorAutomationTags::record( "console.collapse" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "Collapse" ) );
    }

    void OutputLogPanel::drawLevelChips( const LevelCounts& counts )
    {
        // 신호색은 오류 · 경고가 실제로 있을 때 글자에만 — 0 건이면 본문 색이다(빨간 "Error (0)" 은 문제가 있다고 읽힌다).
        const Color* pErrorSignal   = counts[LogLevel::Error] > 0 ? &SW_THEME_COLOR( "Signal", "Error" ) : nullptr;
        const Color* pWarningSignal = counts[LogLevel::Warning] > 0 ? &SW_THEME_COLOR( "Signal", "Warning" ) : nullptr;
        OutputLogPanelInternal::drawLevelChip( _levelEnabledArray[LogLevel::Error], "Error", counts[LogLevel::Error], pErrorSignal, SW_LOCKEY( "EditorConsole", "ShowErrors" ), nullptr );
        OutputLogPanelInternal::drawLevelChip( _levelEnabledArray[LogLevel::Warning], "Warning", counts[LogLevel::Warning], pWarningSignal, SW_LOCKEY( "EditorConsole", "ShowWarnings" ), nullptr );
        OutputLogPanelInternal::drawLevelChip( _levelEnabledArray[LogLevel::Info], "Info", counts[LogLevel::Info], nullptr, SW_LOCKEY( "EditorConsole", "ShowInfo" ), "console.level.info" );
        OutputLogPanelInternal::drawLevelChip( _levelEnabledArray[LogLevel::Trace], "Trace", counts[LogLevel::Trace], nullptr, SW_LOCKEY( "EditorConsole", "ShowTrace" ), nullptr );
    }

    void OutputLogPanel::drawToolbarCommands()
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        // 한 줄 툴바: 자주 쓰는 것(지우기 · 접기 · 레벨 · 검색 · 태그)만 밖에 두고 가끔 켜는 설정과 내보내기는 옵션 메뉴로 — 언리얼 Output Log 의 Filters · Settings 와 같은 나눔.
        // 예전에는 단추 열하나가 두 줄로 접혀 검색 칸이 셋째 줄로 밀렸다.
        StringBuilder<constant::buffer::kMax32> tagLabel;
        if ( _tagFilter.getHiddenCount() > 0 )
            tagLabel.appendFormat( "%# (-%#)###Tags", SW_LOCKEY( "EdWidget", "TagFilter" ), _tagFilter.getHiddenCount() );
        else
            tagLabel.appendFormat( "%####Tags", SW_LOCKEY( "EdWidget", "TagFilter" ) );
        const ImGuiStyle& style         = ImGui::GetStyle();
        const float32     trailing      = EditorChrome::measureSmallButton( tagLabel.c_str() ) + ImGui::GetFrameHeight() + style.ItemSpacing.x * 2.0f;
        const float32     minSearch     = EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "FieldMediumEm" ) );
        const float32     sameLineWidth = EditorChrome::getRemainingLineWidth() - trailing;
        const bool        bSameLine     = sameLineWidth >= minSearch;
        if ( bSameLine )
            ImGui::SameLine();
        const float32 searchWidth = bSameLine ? sameLineWidth : ImGui::GetContentRegionAvail().x - trailing;
        EditorWidgets::drawSearchField( "##log_filter", _filterBuffer, SW_LOCKEY( "EditorConsole", "FilterHint" ), EditorWidth::measured( MathUtil::max( searchWidth, minSearch ) ), false, "console.filter" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "FilterTooltip" ) );

        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, tagLabel.c_str() } ) )
            EditorInputGUI::openPopup( "##LogTagFilter" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "TagFilter" ) );
        drawTagFilterPopup();

        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##consoleOptions", false, SW_EDITOR_ICON( "Settings" ), SW_LOCKEY( "EditorConsole", "Options" ) } ) )
            EditorInputGUI::openPopup( "##ConsoleOptions" );
        EditorAutomationTags::record( "console.options" );
        drawOptionsPopup();
    }

    void OutputLogPanel::drawOptionsPopup()
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##ConsoleOptions" );
        if ( popupScope.isOpen() == false )
            return;
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "AutoScroll" ), _bAutoScroll == SW_TRUE } ) )
            _bAutoScroll = _bAutoScroll == SW_TRUE ? SW_FALSE : SW_TRUE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "AutoScroll" ) );
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "ClearOnPlay" ), _bClearOnPlay == SW_TRUE } ) )
            _bClearOnPlay = _bClearOnPlay == SW_TRUE ? SW_FALSE : SW_TRUE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "ClearOnPlay" ) );
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "PauseOnError" ), _bErrorPause == SW_TRUE } ) )
            _bErrorPause = _bErrorPause == SW_TRUE ? SW_FALSE : SW_TRUE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "ErrorPause" ) );
        ImGui::Separator();
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "CopyVisibleLines" ), false, _visibleList.empty() ? "" : nullptr } ) )
        {
            StringBuilder<constant::buffer::kMax8192> allLogs;
            for ( const LogEntry* pEntry : _visibleList )
            {
                if ( pEntry != nullptr )
                    allLogs.appendFormat( "%#\n", OutputLogRows::formatEntryLine( *pEntry ) );
            }
            ImGui::SetClipboardText( allLogs.c_str() );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "CopyAll" ) );
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "OpenLogFile" ) } ) )
            OutputLogPanelInternal::showLogFileInExplorer();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorConsole", "OpenLogFile" ) );
    }

    void OutputLogPanel::drawLogList( bool bNewLogs )
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        editor::EditorSectionDesc logDesc{};
        logDesc._pID   = "##log_scroll";
        logDesc._flags = editor::EditorSectionFlags::Border | editor::EditorSectionFlags::FillRemaining |
                         editor::EditorSectionFlags::HorizontalScrollbar;
        {
            const ScopedEditorChild log = EditorChrome::beginSection( logDesc );

            // 0건의 이유를 나눠서 알려 준다. 로그가 아직 없는 것, 검색어가 걸러 낸 것, 레벨을 모두
            // 끈 것은 서로 다른 상황이고 고치는 방법도 다르다.
            if ( _visibleList.empty() )
            {
                const EditorListFilter filter{ _cachedFilter };
                if ( _drawSnapshots.empty() )
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorConsole", "NoLogOutput" ) );
                else if ( filter.isActive() )
                    EditorWidgets::drawNoSearchResultHint( filter.getText() );
                else
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorConsole", "AllLevelsHidden" ) );
            }

            // 로그 줄은 고정폭이다 — 시각 · 태그 열이 줄마다 맞아야 읽힌다(본문 UI 는 그로테스크). 줄 높이도 이 글꼴로 잰다.
            const ScopedEditorStyle monoFont( EditorSubsystem::getInEditorScope<const EditorFontSetup>().getMonoFont() );
            // 맨 아래에 붙어 있을 때만 새 로그를 따라간다 — 값은 지난 프레임 배치 기준이다(스크롤은 다음 Begin 에 적용된다).
            const float32 lineHeight = ImGui::GetTextLineHeightWithSpacing();
            const bool    bAtBottom  = OutputLogRows::isScrolledToBottom( ImGui::GetScrollY(), ImGui::GetScrollMaxY(), lineHeight * 0.5f );

            if ( _bRowsChanged == SW_TRUE )
            {
                _selection.clamp( _rows.size() );
                _bRowsChanged = SW_FALSE;
            }
            if ( ImGui::IsMouseDown( ImGuiMouseButton_Left ) == false )
                _bSelectDragging = SW_FALSE;

            const bool    bListHovered = ImGui::IsWindowHovered();
            const float32 rowWidth     = ImGui::GetContentRegionAvail().x;

            EditorVirtualList virtualList( static_cast<int32>( _rows.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                {
                    drawLogRow( rowIndex, rowWidth, lineHeight, bListHovered );
                }
            }

            // Ctrl+C 는 `Editor.Panel.console` 레이어의 액션이다(이 창이 포커스일 때만 켜진다).
            const bool bCopyShortcutPressed = _selection.isSet() && EditorInputGUI::wasActionTriggered( EditorInputAction::ConsoleCopySelection );
            if ( bCopyShortcutPressed )
                copySelectedRows();

            const bool bScrollRequested = _bScrollToEnd == SW_TRUE;
            const bool bScrollDue       = bScrollRequested || ( bNewLogs && bAtBottom );
            if ( _bAutoScroll == SW_TRUE && bScrollDue )
                ImGui::SetScrollHereY( 1.0f );
            _bScrollToEnd = SW_FALSE;
        }

        EditorWidgets::drawCountLabel( static_cast<uint32>( _rows.size() ), static_cast<uint32>( _drawSnapshots.size() ), SW_LOCKEY( "EdWidget", "Lines" ) );
        ImGui::SameLine();
        drawCommandLine();
    }

    void OutputLogPanel::drawLogRow( int32 rowIndex, float32 rowWidth, float32 lineHeight, bool bListHovered )
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        const OutputLogRow&   row   = _rows[static_cast<size_t>( rowIndex )];
        const OutputLogEntry& entry = *row._pEntry;
        // 테스트가 선언한 줄(`OutputLogEntry::_bExpected`)은 신호색 대신 흐린 색으로 — 진짜 오류와 눈으로 갈린다.
        const Color&         levelColor = entry._bExpected ? SW_THEME_COLOR( "Base", "TextMuted" ) : OutputLogPanelInternal::getLevelColor( entry._level );
        const ScopedEditorID idScope( rowIndex );

        const ImVec2 rowMin = ImGui::GetCursorScreenPos();
        const ImVec2 rowMax{ rowMin.x + rowWidth, rowMin.y + lineHeight };
        if ( _selection.isSelected( rowIndex ) )
            ImGui::GetWindowDrawList()->AddRectFilled( rowMin, rowMax, ImGui::GetColorU32( ImGuiCol_Header ) );

        if ( row._repeatCount > 1 )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( levelColor ), "(%u)", row._repeatCount );
            ImGui::SameLine( 0.0f, ImGui::GetStyle().ItemInnerSpacing.x );
        }
        // 줄마다 되풀이되는 머리는 줄인다: 날짜는 빼고 시각만, 수준은 Info 가 아닐 때만 적는다 — 언리얼 Output Log 의 "Category: Warning: …" 처럼
        // 눈이 메시지에 먼저 닿는다. 날짜 · 수준을 포함한 전체 줄은 복사(Copy)와 로그 파일에 그대로 남는다.
        const string_view timestamp{ entry._timeText };
        const size_t      dateEnd   = timestamp.rfind( ' ' );
        const string_view timeOfDay = dateEnd == string_view::npos ? timestamp : timestamp.substr( dateEnd + 1 ); // 보이는 줄마다 프레임마다 지으므로 사본을 만들지 않는다
        ImGui::TextDisabled( "%.*s", static_cast<int>( timeOfDay.size() ), timeOfDay.data() );
        ImGui::SameLine( 0.0f, 0.0f );
        {
            const ScopedEditorStyle textColor{
                { ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) }
            };
            ImGui::Text( " %s:", entry._tag.c_str() );
        }
        if ( entry._level != LogLevel::Info )
        {
            ImGui::SameLine( 0.0f, 0.0f );
            if ( entry._bExpected )
                ImGui::TextColored( EditorColorUtil::toImVec4( levelColor ), " %s (%s):", ParsedLogLine::getLevelLabel( entry._level ), SW_LOCKEY( "EdText", "ExpectedByTest" ) );
            else
                ImGui::TextColored( EditorColorUtil::toImVec4( levelColor ), " %s:", ParsedLogLine::getLevelLabel( entry._level ) );
        }
        ImGui::SameLine( 0.0f, 0.0f );
        ImGui::TextUnformatted( " " );
        ImGui::SameLine( 0.0f, 0.0f );
        ImGui::TextUnformatted( entry._message.c_str() );

        if ( entry._file.empty() == false && ImGui::IsItemHovered( ImGuiHoveredFlags_DelayShort ) )
        {
            const string tooltipText = SW_LOCKEYFORMAT( "EditorConsole", "EntrySource", TextArgumentList().addText( "file", entry._file.c_str() ).addInteger( "line", entry._line ) );
            EditorWidgets::drawTooltip( tooltipText.c_str() );
        }
        if ( EditorInputGUI::wasItemDoubleClicked() )
            OutputLogPanelInternal::openEntryInIDE( entry );

        // 줄을 누르면 고르고, 누른 채 끌거나 Shift 로 누르면 넓히고, Ctrl 로 누르면 넣고 뺀다(언리얼 Output Log 의 여러 줄 선택). 선택 밖 줄을 오른쪽으로 누르면 그 줄만 고른다(R2).
        if ( bListHovered && ImGui::IsMouseHoveringRect( rowMin, rowMax, false ) )
        {
            const EditorPointerState pointer = EditorInputGUI::getPointerState();
            if ( pointer.wasPressed( EditorMouseButton::Left ) )
            {
                _selection.select( rowIndex, SelectionModeInfo::fromModifiers( pointer._modifierMask ) );
                _bSelectDragging = SW_TRUE;
            }
            else if ( pointer.wasPressed( EditorMouseButton::Right ) && _selection.isSelected( rowIndex ) == false )
            {
                _selection.select( rowIndex );
                _bSelectDragging = SW_FALSE;
            }
            else if ( _bSelectDragging == SW_TRUE )
            {
                _selection.extendTo( rowIndex );
            }
        }

        drawLogRowContextMenu( entry );
    }

    void OutputLogPanel::drawLogRowContextMenu( const LogEntry& entry )
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        const ScopedEditorPopup popupScope = EditorInputGUI::beginItemContextMenu( "LogEntryCtx" );
        if ( popupScope.isOpen() == false )
            return;
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "OpenInIDE" ) } ) )
            OutputLogPanelInternal::openEntryInIDE( entry );
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "CopyMessage" ) } ) )
            ImGui::SetClipboardText( entry._message.c_str() );
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "CopyFullLogLine" ) } ) )
        {
            const string full = OutputLogRows::formatEntryLineWithSource( entry );
            ImGui::SetClipboardText( full.c_str() );
        }
        fixed_string<constant::buffer::kMax64> copySelectedLabel;
        formatstring( copySelectedLabel, "Copy Selected (%# lines)", _selection.getCount() );
        if ( EditorWidgets::drawMenuItem( { copySelectedLabel.c_str(), false, _selection.isSet() ? nullptr : "", EditorButtonShortcut::ofText( "Ctrl+C" ) } ) )
            copySelectedRows();
    }

    void OutputLogPanel::drawCommandLine()
    {
        EditorWidth::fill().applyToNextItem();
        constexpr ImGuiInputTextFlags kFlags     = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackCompletion;
        const bool                    bSubmitted = EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##ConsoleCommand" ), SW_LOCKEY( "EditorConsole", "CommandHint" ), _commandBuffer.data(),
                                                                                     _commandBuffer.capacity(), kFlags, &OutputLogPanelInternal::onCommandLineEdit, &_devConsole );
        if ( bSubmitted )
        {
            (void)_devConsole.submit( _commandBuffer.c_str() );                     // 답 · 실패는 로그로 남아 이 패널에 보인다
            Memory::secureZero( _commandBuffer.data(), _commandBuffer.capacity() ); // 친 줄에 비밀 인자가 들 수 있다. ImGui 가 쓴 칸 전체를 지운다
            _commandBuffer.clear();
            _bAutoScroll  = SW_TRUE;
            _bScrollToEnd = SW_TRUE;                                                   // 친 명령의 답을 보도록 맨 아래로 내린다
            ImGui::SetKeyboardFocusHere( OutputLogPanelInternal::kFocusPreviousItem ); // 이어서 칠 수 있게 입력 줄에 머문다
        }
    }

    bool OutputLogPanel::isMessageInSnapshot( string_view message ) const
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        return VectorUtil::containsBy<&LogEntry::_message>( _drawSnapshots, message );
    }

    bool OutputLogPanel::isMessageVisible( string_view message ) const
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        for ( const LogEntry* pEntry : _visibleList )
        {
            if ( pEntry != nullptr && pEntry->_message == message )
                return true;
        }
        return false;
    }

    void OutputLogPanel::clearEntries()
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        ScopedLock<mutex> lock{ _entriesMutex };
        _entries.clear();
        _drawSnapshots.clear();
        _visibleList.clear();
        _rows.clear();
        _selection.clear();
        _bSelectDragging = SW_FALSE;
        _snapshotSerial  = _entrySerial;
        ++_snapshotGeneration;
        _visibleGeneration = _snapshotGeneration; // 빈 목록은 빈 복사본과 맞다
        _bHasNewLogs       = false;
    }

    void OutputLogPanel::copySelectedRows() const
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        if ( _selection.isSet() == false )
            return;
        string      text;
        const int32 rowCount = static_cast<int32>( _rows.size() );
        for ( int32 rowIndex = _selection.getFirst(); rowIndex <= _selection.getLast() && rowIndex < rowCount; ++rowIndex )
        {
            if ( _selection.isSelected( rowIndex ) == false )
                continue;
            text += OutputLogRows::formatEntryLine( *_rows[rowIndex]._pEntry );
            text += "\n";
        }
        ImGui::SetClipboardText( text.c_str() );
    }

    void OutputLogPanel::updatePlayReactions()
    {
        const bool bStopped          = OutputLogViewModel::isPlayStopped();
        const bool bClearOnPlayStart = _bClearOnPlay == SW_TRUE && _bWasStopped == SW_TRUE && bStopped == false;
        if ( bClearOnPlayStart )
            clearEntries();
        _bWasStopped = bStopped ? SW_TRUE : SW_FALSE;

        uint64 errorSerial{ 0 };
        {
            ScopedLock<mutex> lock{ _entriesMutex };
            errorSerial = _errorSerial;
        }
        // 오류는 로그를 쓴 다음 그리기에서 본다 — 그 프레임이 끝나기 전에 멈추는 유니티 Error Pause 보다 한 프레임 늦다.
        const bool bPauseOnNewError = _bErrorPause == SW_TRUE && errorSerial != _seenErrorSerial && OutputLogViewModel::isPlayRunning();
        if ( bPauseOnNewError )
            OutputLogViewModel::pausePlay();
        _seenErrorSerial = errorSerial;
    }

    void OutputLogPanel::drawTagFilterPopup()
    {
        _uiThread.assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##LogTagFilter" );
        if ( popupScope.isOpen() == false )
            return;
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "ShowAll" ) } ) )
            _tagFilter.showAll();
        ImGui::Separator();
        for ( const string& tag : updateSnapshotTags() )
        {
            bool bVisible = _tagFilter.isTagVisible( tag );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, tag.empty() ? "(none)" : tag.c_str(), &bVisible } ) )
                _tagFilter.setTagVisible( tag, bVisible );
        }
    }

    const vector<string>& OutputLogPanel::updateSnapshotTags()
    {
        if ( _tagCacheGeneration == _snapshotGeneration )
            return _tagCaches;
        // 지금 보관하고 있는 로그에 나온 태그만 보인다.
        _tagCaches.clear();
        _tagCaches.reserve( _drawSnapshots.size() );
        for ( const OutputLogEntry& entry : _drawSnapshots )
        {
            _tagCaches.push_back( string{ OutputLogPanelInternal::getEntryCategory( entry ) } );
        }
        VectorUtil::sortUnique( _tagCaches );
        _tagCacheGeneration = _snapshotGeneration;
        return _tagCaches;
    }

    void OutputLogPanel::shutdown()
    {
        _logListenerSubscription.reset();
    }

    void OutputLogPanel::onLogWritten( const LogEntry& entry )
    {
        OutputLogEntry consoleEntry;
        static_cast<LogEntry&>( consoleEntry ) = entry;
        // 받는 순간 묻는다 — 선언은 케이스 · 시나리오 단계가 도는 동안만 살고, 로그는 부른 스레드에서 바로 온다. 시나리오는 로그 게이트와 같은 판정(`classify`)을 읽는다
        // (`<AllowLog>` 는 나와도 되는 줄일 뿐 기대한 줄이 아니라 경고색 그대로다). 언리얼 Automation 의 `AddExpectedError` 도 기대 오류를 로그 출력에서 따로 표시한다.
        const bool bScenarioDeclared = _pScenarioLogPolicy != nullptr &&
                                       _pScenarioLogPolicy->classify( entry._level, entry._pID != nullptr ? string_view{ entry._pID } : string_view{} ) == LogCheckResult::Declared;
        consoleEntry._bExpected      = bScenarioDeclared || ( LogCheck::isCheckedLevel( entry._level ) && test::isExpectedLog( entry._pID ) );
        ScopedLock<mutex> lock{ _entriesMutex };
        if ( entry._level == LogLevel::Error && consoleEntry._bExpected == false )
            ++_errorSerial; // 오류 때 멈춤은 진짜 오류에만
        _entries.push_back( std::move( consoleEntry ) );
        ++_entrySerial;
        while ( _entries.size() > constant::buffer::kMax2048 )
        {
            _entries.pop_front();
        }
        _bHasNewLogs = true;
    }
} // namespace sw::editor
