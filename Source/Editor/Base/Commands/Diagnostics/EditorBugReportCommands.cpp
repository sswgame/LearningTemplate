/**
 * @file EditorBugReportCommands.cpp
 * @brief 에디터 커맨드 "Report Bug (BugReport)" — 엔진의 `BugReport::makeInputs` 로 입력을 모아 `BugReport::capture` 를 부르고 결과 폴더를 알림으로 보입니다(Help 메뉴).
 * @details 메모를 붙이려면 Output Log 입력 줄에 `bugreport <메모>` 를 칩니다. 그 위치로 돌아가기는 `bugreport.goto [폴더]` 입니다.
 */
#include "pch.h"

#include "Dev/Tools/Client/Capture/BugReport.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 지금 상태를 BugReport 폴더에 모으고 그 폴더를 알립니다. */
        void runReportBug()
        {
            AbsolutePath folder;
            const bool   bCaptured = BugReport::capture( BugReport::makeInputs( "editor" ), folder );
            if ( bCaptured )
                editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyBugReportSaved" ), folder.str(), NotificationType::Success } );
            else
                editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyBugReportTitle" ), SW_LOCKEY( "EdCommon", "NotifyBugReportFailed" ), NotificationType::Error } );
        }
    } // namespace

    SW_EDITOR_COMMAND( ReportBug, "help.reportBug", "Report Bug (BugReport)",
                       "Collects a screenshot, logs, a scene copy, the camera spot and a repro command into BugReports/<time>/ (bugreport.goto returns to that spot)",
                       EditorCommandInfo( "Editor", SW_EDITOR_ICON_NAME( "Bug" ) ).inMenu( EditorMenuType::Help, 9200 ).withKey( Key::F12, ModifierKey::Ctrl | ModifierKey::Shift ),
                       &runReportBug, nullptr, NoScene, nullptr );
} // namespace sw::editor
