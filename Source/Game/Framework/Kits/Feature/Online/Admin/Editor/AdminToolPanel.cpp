#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/AdminToolPanel.h"

#include "Core/Container/EnumArray.h"
#include "Core/Memory/Memory.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/Model/AdminToolSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw
{
    // Admin 키트의 글(에디터 현지화 폴더의 `plugins/admin/`) — 이 모듈이 올라온 동안 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다(언리얼 플러그인 현지화 타깃)
    SW_LOCALIZATION_PROJECT( AdminKit, "editor/localization/plugins/admin/admin.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    namespace
    {
        struct AdminToolPanelInternal
        {
            static constexpr float32          kNarrowFieldColumns      = 19.0f; ///< 글자 칸 · 줄 수
            static constexpr float32          kAuditTableLines         = 6.0f;
            static constexpr float32          kReportTableLines        = 7.0f;
            static constexpr float32          kSmallNumberFieldColumns = 16.0f;
            static constexpr EditorTextExtent kInitialSize             = EditorTextExtent::ofText( 96.0f, 45.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr int64            kDefaultAmount           = 100;
            static constexpr int64            kDefaultSanctionSeconds  = constant::time::kSecondsPerHour;
            static constexpr int64            kDefaultWindowSeconds    = constant::time::kSecondsPerHour;
            /** @brief 글 칸 너비(글자 칸 수)입니다. */
            static constexpr float32 kShortFieldColumns        = 23.0f;
            static constexpr float32 kNumberFieldColumns       = 21.0f;
            static constexpr float32 kMediumFieldColumns       = 28.0f;
            static constexpr float32 kMemoFieldColumns         = 34.0f;
            static constexpr float32 kAnnouncementFieldColumns = 52.0f;
            static constexpr float32 kHourFieldColumns         = 11.0f;
        };
    } // namespace

    AdminToolPanel::AdminToolPanel()
        : EditorPanel( EditorPanelOpenState::Closed, AdminToolPanelInternal::kInitialSize )
        , _gmAddressText{}
        , _loginNameText{}
        , _arrPassword{}
        , _accountText{ "100" } // 메모리 제공자의 첫 계정(`FakeAdminProvider::kSeedPlayerID`)이다
        , _assetText{ "cur.gold" }
        , _memoText{}
        , _reasonText{ "gm.notice" }
        , _auditSubjectText{}
        , _scopeText{ "all" }
        , _sanctionScopeText{}
        , _maintenanceKeyText{ "maintenance.default" }
        , _announcementText{}
        , _eventJSONText{}
        , _eventIDText{}
        , _rollbackAssetText{}
        , _amount{ AdminToolPanelInternal::kDefaultAmount }
        , _sanctionSeconds{ AdminToolPanelInternal::kDefaultSanctionSeconds }
        , _maintenanceSeconds{ AdminToolPanelInternal::kDefaultWindowSeconds }
        , _announcementSeconds{ AdminToolPanelInternal::kDefaultWindowSeconds }
        , _announcementID{ 1 }
        , _announcementPriority{ 0 }
        , _rollbackHours{ 1 }
        , _sanctionType{ ServiceSanctionType::ChatMute }
        , _channelNumber{ 1 }
        , _scopedType{ ServiceScopedSanctionType::ChatMute }
        , _bRefund{ SW_FALSE }
    {
    }

    void AdminToolPanel::drawContent()
    {
        AdminToolSubsystem* pSession = EditorSubsystem::findInEditorScope<AdminToolSubsystem>();
        if ( pSession == nullptr )
            return; // 이 확장의 서브시스템이 아직 걸리지 않았다(프레임 앞 sync 전)
        AdminToolSubsystem& session = *pSession;
        session.updateConnection();
        drawProviderBar( session );
        ImGui::Separator();
        drawAccountSection( session );
        drawAdjustSection( session );
        drawRollbackSection( session );
        drawSanctionSection( session );
        drawAuditSection( session );
        drawReportSection( session );
        drawDirectorySection( session );
        drawLiveEventSection( session );
        ImGui::Separator();
        EditorWidgets::drawPanelStatus( session.getStatusLine().empty() ? "Ready" : session.getStatusLine().c_str() );
    }

    void AdminToolPanel::drawProviderBar( AdminToolSubsystem& session )
    {
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "Provider", TextArgumentList().addText( "providerName", session.getProvider().getProviderName() ) ).c_str() );
        if ( session.getProvider().isLive() == false )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(no server needed)" );
            // 메모리 제공자일 때만 보내는 GM 의 등급을 고른다. 서버에서는 계정의 등급을 서버가 읽는다.
            FakeAdminProvider&  fake       = session.getFakeProvider();
            constexpr AdminRole kArrRole[] = { AdminRole::Viewer, AdminRole::Support, AdminRole::Operator, AdminRole::Super };
            EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNarrowFieldColumns );
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "ActingRole" ), "Acting role" ), AdminProtocol::toString( fake.getActingRole() ) ) )
            {
                for ( const AdminRole role : kArrRole )
                {
                    if ( EditorWidgets::drawSelectable( { AdminProtocol::toString( role ), role == fake.getActingRole() } ) )
                        fake.setActingRole( role );
                }
            }
            EditorAutomationTags::record( "admin.role" );
        }

        // 서버의 GM 포트(서버 설정 `_adminServicePort`)에 GM 계정으로 로그인해 연결한다.
        EditorWidgets::drawTextField( "GM port (host:port)", _gmAddressText, EditorWidth::columns( AdminToolPanelInternal::kMediumFieldColumns ) );
        EditorWidgets::drawTextField( "GM account", _loginNameText, EditorWidth::columns( AdminToolPanelInternal::kShortFieldColumns ) );
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "GMPassword" ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNarrowFieldColumns );
        EditorWidgets::inputText( SW_WIDGET_ID( "##GMpassword" ), _arrPassword, kPasswordCapacity, ImGuiInputTextFlags_Password );
        // 실패한 연결도 다시 걸 수 있다 - 예전에는 Failed 를 연결된 것으로 보아 Connect 단추가 사라져 Disconnect 를 먼저 눌러야 했다.
        const bool bCanOpen = session.getConnection().canOpen();
        if ( bCanOpen && EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Connect" ) } ) )
        {
            const expected<void> opened = session.connectWithLogin( _gmAddressText, "editor", _loginNameText, _arrPassword );
            Memory::secureZero( _arrPassword, sizeof( _arrPassword ) ); // 비밀번호를 입력 칸에 남기지 않는다(로그인 도우미가 받아 갔다)
            if ( opened.has_value() == false )
                SW_LOG_WARNING_ID( "AdminToolPanel.AdminToolGMConnection", "Admin tool: GM connection failed - %#", opened.error() );
        }
        if ( bCanOpen == false && EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Disconnect" ) } ) )
            session.disconnectServer();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "GMConnection", TextArgumentList().addText( "stateText", session.getConnection().getStateText() ) ).c_str() );
        const AccountGMLogin& login = session.getConnection().getLogin();
        if ( login.getState() == RunState::Failed )
            ImGui::TextDisabled( "%s", login.getFailureText().c_str() ); // 서버가 거절한 로그인 — 서버가 준 이유 글을 그대로 보인다
    }

    void AdminToolPanel::drawAccountSection( AdminToolSubsystem& session )
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Account" ) );

        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "AccountIdHex" ), "Account id (hex)" ), _accountText, EditorWidth::columns( AdminToolPanelInternal::kShortFieldColumns ) );
        EditorAutomationTags::record( "admin.account" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Lookup" ) } ) )
        {
            AccountID accountID = kInvalidAccountID;
            if ( AdminToolSubsystem::parseAccountID( _accountText, accountID ) )
                session.requestLookup( accountID );
            else
                SW_LOG_WARNING_ID( "AdminToolPanel.AdminToolAccountId", "Admin tool: account id must be a non-zero hex number" );
        }
        EditorAutomationTags::record( "admin.lookup" );

        if ( session.hasLookup() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "LookUpAnAccountToSeeItsBalances" ) );
            return;
        }

        const AdminReply& lookup = session.getLookup();
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "Id", TextArgumentList().addText( "displayName", lookup._identity._displayName.c_str() ).addText( "accountID", AdminToolSubsystem::formatAccountID( lookup._identity._accountID ).c_str() ).addText( "presence", lookup._bOnline == SW_TRUE ? "online" : "offline" ) ).c_str() );

        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp;
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##AdminBalance", { { "Asset" }, { "Amount" } }, kTableFlags ) )
        {
            for ( const LedgerBalance& balance : lookup._listBalance )
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                ImGui::TextUnformatted( balance._assetID.getText().c_str() );
                ImGui::TableSetColumnIndex( 1 );
                ImGui::TextUnformatted( AdminToolSubsystem::formatBalance( balance ).c_str() );
            }
        }

        const UnixMilliseconds now = AdminToolSubsystem::getNow(); // 제재 종류마다 시계를 읽지 않는다
        for ( const ServiceSanctionType type : EnumRange<ServiceSanctionType>{} )
        {
            if ( type != ServiceSanctionType{} )
                ImGui::SameLine();
            const string state = AdminToolSubsystem::formatSanction( lookup._sanction._arrUntilByType[type], now );
            ImGui::Text( "%s: %s", EnumNameCache::getEnumName( type ), state.c_str() );
        }
    }

    void AdminToolPanel::drawAdjustSection( AdminToolSubsystem& session )
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "GrantRevoke" ) );

        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "AssetId" ), "Asset id" ), _assetText, EditorWidth::columns( AdminToolPanelInternal::kShortFieldColumns ) );
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "Amount" ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNumberFieldColumns );
        EditorWidgets::inputScalar( SW_WIDGET_ID( "##Amount" ), ImGuiDataType_S64, &_amount, nullptr, nullptr, nullptr, 0, "admin.amount" );
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "MemoTicket" ), "Memo (ticket)" ), _memoText, EditorWidth::columns( AdminToolPanelInternal::kMemoFieldColumns ) );
        EditorAutomationTags::record( "admin.memo" );
        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdPlugin", "RefundRevokeMayLeaveADebt" ) }, _bRefund );

        AccountID  accountID     = kInvalidAccountID;
        const bool bAccountValid = AdminToolSubsystem::parseAccountID( _accountText, accountID );
        // 칸은 크기다 - 음수를 그대로 두면 Grant 가 회수하고 Revoke 가 지급했다.
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bAccountValid == false || AdminToolSubsystem::isAdjustAmountValid( _amount ) == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Grant" ) } ) )
                session.requestAdjust( accountID, _assetText, _amount, false, _memoText );
            EditorAutomationTags::record( "admin.grant" );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Revoke" ) } ) )
                session.requestAdjust( accountID, _assetText, -_amount, _bRefund == SW_TRUE, _memoText );
            EditorAutomationTags::record( "admin.revoke" );
        }
    }

    void AdminToolPanel::drawRollbackSection( AdminToolSubsystem& session )
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Rollback" ) );

        // 대상 계정은 위 계정 칸, 메모는 지급 · 회수의 메모 칸이다
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "RollbackAsset" ), "Asset filter (empty: all)" ), _rollbackAssetText, EditorWidth::columns( AdminToolPanelInternal::kShortFieldColumns ) );
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginWidget", "RollbackHours" ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kHourFieldColumns );
        EditorWidgets::inputScalar( SW_WIDGET_ID( "##RollbackHours" ), ImGuiDataType_S32, &_rollbackHours, nullptr, nullptr, nullptr, 0, "admin.rollback.hours" );

        AccountID  accountID     = kInvalidAccountID;
        const bool bAccountValid = AdminToolSubsystem::parseAccountID( _accountText, accountID );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bAccountValid == false || _rollbackHours <= 0 );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "PreviewRollback" ) } ) )
                session.requestRollbackPreview( accountID, _rollbackAssetText, static_cast<int64>( _rollbackHours ) * constant::time::kSecondsPerHour );
            EditorAutomationTags::record( "admin.rollback.preview" );
        }

        const AdminReply& rollback = session.getRollback();
        for ( const AdminRollbackLine& line : rollback._listRollback )
        {
            const utf8* const pStatusName = line._status == AdminRollbackStatus::Blocked ? EnumNameCache::getEnumName( line._blockReason ) : EnumNameCache::getEnumName( line._status );
            ImGui::Text( "%s %s: %s", AdminToolSubsystem::formatClock( line._time ).c_str(), line._reason.c_str(), pStatusName );
            for ( const LedgerPosting& posting : line._listPosting )
            {
                ImGui::BulletText( "%s -> %s: %s %lld", EnumNameCache::getEnumName( posting._from._type ), EnumNameCache::getEnumName( posting._to._type ), posting._assetID.getText().c_str(), static_cast<long long>( posting._amount ) );
            }
        }
        if ( rollback._nextCursor.empty() == false && EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "NextRollbackPage" ) } ) )
            session.requestRollbackNextPage();
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _memoText.empty() || rollback._listRollback.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "ApplyRollback" ) } ) )
                session.requestRollbackApply( _memoText );
            EditorAutomationTags::record( "admin.rollback.apply" );
        }
    }

    void AdminToolPanel::drawSanctionSection( AdminToolSubsystem& session )
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Sanction" ) );

        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNumberFieldColumns );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Type" ), "Type" ), EnumNameCache::getEnumName( _sanctionType ) ) )
        {
            for ( const ServiceSanctionType type : EnumRange<ServiceSanctionType>{} )
            {
                if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( type ), type == _sanctionType } ) )
                    _sanctionType = type;
                if ( type == ServiceSanctionType::MatchBan )
                    EditorAutomationTags::record( "admin.sanction.type.matchBan" );
            }
        }
        else
        {
            EditorAutomationTags::record( "admin.sanction.type" ); // 닫혀 있을 때의 마지막 항목이 콤보 칸이다
        }
        // 범위를 적으면 위의 전체 제재 종류 대신 범위 제재 종류로 건다
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "SanctionScope" ), "SanctionScope" ), _sanctionScopeText,
                                      EditorWidth::columns( AdminToolPanelInternal::kShortFieldColumns ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNumberFieldColumns );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "ScopedType" ), "ScopedType" ), EnumNameCache::getEnumName( _scopedType ) ) )
        {
            for ( const ServiceScopedSanctionType type : EnumRange<ServiceScopedSanctionType>{} )
            {
                if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( type ), type == _scopedType } ) )
                    _scopedType = type;
            }
        }
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "Seconds" ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNumberFieldColumns );
        EditorWidgets::inputScalar( SW_WIDGET_ID( "##Seconds" ), ImGuiDataType_S64, &_sanctionSeconds );
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "ReasonCode" ), "Reason code" ), _reasonText, EditorWidth::columns( AdminToolPanelInternal::kShortFieldColumns ) );

        AccountID  accountID     = kInvalidAccountID;
        const bool bAccountValid = AdminToolSubsystem::parseAccountID( _accountText, accountID );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bAccountValid == false );
            // 기간 0 은 해제의 뜻이다 - 거는 단추가 해제를 보내지 않게 한다.
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( AdminToolSubsystem::isSanctionDurationValid( _sanctionSeconds ) == false );
                if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "ApplySanction" ) } ) )
                    requestSanctionFromInput( session, accountID, _sanctionSeconds );
            }
            EditorAutomationTags::record( "admin.sanction.apply" );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "LiftSanction" ) } ) )
                requestSanctionFromInput( session, accountID, 0 );
            EditorAutomationTags::record( "admin.sanction.lift" );

            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "ChannelNumber" ) );
            EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNumberFieldColumns );
            EditorWidgets::inputScalar( SW_WIDGET_ID( "##ChannelNumber" ), ImGuiDataType_U32, &_channelNumber );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "AssignChannelOperator" ) } ) )
                session.requestChannelOperator( accountID, _channelNumber, true, _memoText );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "RemoveChannelOperator" ) } ) )
                session.requestChannelOperator( accountID, _channelNumber, false, _memoText );
        }
    }

    void AdminToolPanel::requestSanctionFromInput( AdminToolSubsystem& session, AccountID accountID, int64 durationSeconds )
    {
        if ( _sanctionScopeText.empty() )
            session.requestSanction( accountID, _sanctionType, durationSeconds, _reasonText, _memoText );
        else
            session.requestScopedSanction( accountID, _sanctionScopeText, _scopedType, durationSeconds, _reasonText, _memoText );
    }

    void AdminToolPanel::drawAuditSection( AdminToolSubsystem& session )
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "AuditLog" ) );

        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "SubjectPrefix" ), "Subject prefix" ), _auditSubjectText, EditorWidth::columns( AdminToolPanelInternal::kMediumFieldColumns ) );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "ListAudit" ) } ) )
            session.requestAudit( _auditSubjectText );
        EditorAutomationTags::record( "admin.audit.list" );

        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        const ScopedEditorTable   table       = EditorWidgets::beginHeaderTable( "##AdminAudit", { { "Time (UTC)" }, { "Action" }, { "Subject" }, { "Change" }, { "Memo" } }, kTableFlags,
                                                                                 EditorSize{ EditorWidth::inherit(), EditorHeight::lines( AdminToolPanelInternal::kAuditTableLines ) } );
        if ( table.isOpen() == false )
            return;
        const vector<ServiceAuditEntry>& listAudit = session.getAuditRows();
        EditorVirtualList                list( static_cast<int32>( listAudit.size() ) ); // 보이는 줄만 시각 글을 만든다
        while ( list.step() )
        {
            for ( int32 row = list.getBegin(); row < list.getEnd(); ++row )
            {
                const ServiceAuditEntry& entry = listAudit[static_cast<size_t>( row )];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                ImGui::TextUnformatted( AdminToolSubsystem::formatClock( entry._time ).c_str() );
                ImGui::TableSetColumnIndex( 1 );
                ImGui::TextUnformatted( entry._action.c_str() );
                ImGui::TableSetColumnIndex( 2 );
                ImGui::TextUnformatted( entry._subject.c_str() );
                ImGui::TableSetColumnIndex( 3 );
                ImGui::Text( "%s -> %s", entry._before.c_str(), entry._after.c_str() );
                ImGui::TableSetColumnIndex( 4 );
                ImGui::TextUnformatted( entry._memo.c_str() );
            }
        }
    }

    void AdminToolPanel::drawReportSection( AdminToolSubsystem& session )
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Reports" ) );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "OpenReports" ) } ) )
            session.requestReports( true );
        EditorAutomationTags::record( "admin.report.list" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "ClosedReports" ) } ) )
            session.requestReports( false );

        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        // 처리 명령은 표를 다 그린 뒤 보낸다 — 메모리 제공자는 그 자리에서 답하고, 답을 받은 세션이 신고 목록을 다시 받아 바꾼다.
        // 그리는 중에 보내면 지금 도는 목록(`getReports`)이 바뀌어 반복자가 풀린 메모리를 가리킨다.
        string              resolveKey;
        string              takeDownKey;
        ServiceReportStatus resolveStatus = ServiceReportStatus::Resolved;
        {
            const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##AdminReport", { { "Time (UTC)" }, { "Reason" }, { "Target" }, { "Reported line" }, { "Action" } }, kTableFlags,
                                                                             EditorSize{ EditorWidth::inherit(), EditorHeight::lines( AdminToolPanelInternal::kReportTableLines ) } );
            if ( table.isOpen() == false )
                return;
            const vector<ServiceReport>& listReport = session.getReports();
            EditorVirtualList            list( static_cast<int32>( listReport.size() ) ); // 보이는 줄만 시각 · 계정 글을 만든다
            while ( list.step() )
            {
                for ( int32 row = list.getBegin(); row < list.getEnd(); ++row )
                {
                    const ServiceReport& report = listReport[static_cast<size_t>( row )];
                    const ScopedEditorID idScope( report._reportKey.c_str() );
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex( 0 );
                    ImGui::TextUnformatted( AdminToolSubsystem::formatClock( report._created ).c_str() );
                    ImGui::TableSetColumnIndex( 1 );
                    ImGui::TextUnformatted( report._reason.c_str() );
                    ImGui::TableSetColumnIndex( 2 );
                    ImGui::TextUnformatted( AdminToolSubsystem::formatAccountID( report._targetID ).c_str() );
                    ImGui::TableSetColumnIndex( 3 );
                    ImGui::TextUnformatted( report._listLine.empty() ? "" : report._listLine.back()._text.c_str() ); // 마지막 줄이 신고 대상이다
                    ImGui::TableSetColumnIndex( 4 );
                    const bool bOpen = report._status == ServiceReportStatus::Open;
                    {
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bOpen == false || _memoText.empty() );
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "Resolve" ) } ) )
                        {
                            resolveKey    = report._reportKey;
                            resolveStatus = ServiceReportStatus::Resolved;
                        }
                        if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "Dismiss" ) } ) )
                        {
                            resolveKey    = report._reportKey;
                            resolveStatus = ServiceReportStatus::Dismissed;
                        }
                    }
                    // 콘텐츠 신고는 마지막 줄이 콘텐츠 키다. 처리한 신고의 콘텐츠도 내릴 수 있다
                    if ( report._category == ServiceReportConstant::kUserContentCategory && report._listLine.empty() == false )
                    {
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _memoText.empty() );
                        if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "TakeDownContent" ) } ) )
                            takeDownKey = report._listLine.back()._text;
                    }
                }
            }
        }
        if ( resolveKey.empty() == false )
            session.requestResolveReport( resolveKey, resolveStatus, _memoText );
        if ( takeDownKey.empty() == false )
            session.requestTakeDownContent( takeDownKey, _memoText );
    }

    void AdminToolPanel::drawDirectorySection( AdminToolSubsystem& session )
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "MaintenanceAnnouncement" ) );

        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "ScopeAllOrServerType" ), "Scope (all or server type)" ), _scopeText, EditorWidth::columns( AdminToolPanelInternal::kShortFieldColumns ) );
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "MessageKey" ), "Message key" ), _maintenanceKeyText, EditorWidth::columns( AdminToolPanelInternal::kMediumFieldColumns ) );
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "MaintenanceSeconds0UntilCleared" ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNumberFieldColumns );
        EditorWidgets::inputScalar( SW_WIDGET_ID( "##Maintenanceseconds0untilcleared" ), ImGuiDataType_S64, &_maintenanceSeconds );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _memoText.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "StartMaintenance" ) } ) )
                session.requestSetMaintenance( _scopeText, _maintenanceKeyText, _maintenanceSeconds, _memoText );
            EditorAutomationTags::record( "admin.maintenance.set" );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "EndMaintenance" ) } ) )
                session.requestClearMaintenance( _scopeText, _memoText );
        }

        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "AnnouncementId" ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kSmallNumberFieldColumns );
        EditorWidgets::inputScalar( SW_WIDGET_ID( "##Noticeid" ), ImGuiDataType_S64, &_announcementID );
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "Priority" ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kSmallNumberFieldColumns );
        EditorWidgets::inputInt( SW_WIDGET_ID( "##Priority" ), &_announcementPriority );
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "AnnouncementSeconds0UntilRemoved" ) );
        EditorChrome::setNextItemWidthColumns( AdminToolPanelInternal::kNumberFieldColumns );
        EditorWidgets::inputScalar( SW_WIDGET_ID( "##Noticeseconds0untilremoved" ), ImGuiDataType_S64, &_announcementSeconds );
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "AnnouncementText" ), "Notice text" ), _announcementText, EditorWidth::columns( AdminToolPanelInternal::kAnnouncementFieldColumns ) );
        const bool bAnnouncementReady = _memoText.empty() == false && _announcementID > 0;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bAnnouncementReady == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "PostAnnouncement" ) } ) )
                session.requestPostAnnouncement( static_cast<uint64>( _announcementID ), _announcementText, _announcementPriority, _announcementSeconds, _memoText );
            EditorAutomationTags::record( "admin.notice.post" );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "RemoveAnnouncement" ) } ) )
                session.requestRemoveAnnouncement( static_cast<uint64>( _announcementID ), _memoText );
        }
    }

    void AdminToolPanel::drawLiveEventSection( AdminToolSubsystem& session )
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "LiveEvents" ) );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "ListLiveEvents" ) } ) )
            session.requestLiveEvents();
        EditorAutomationTags::record( "admin.liveevent.list" );
        const vector<AdminLiveEventView>& listView = session.getLiveEvents();
        EditorVirtualList                 list( static_cast<int32>( listView.size() ) ); // 이벤트마다 JSON 글(최대 `kMaxEventJSONSize`)을 그리므로 보이는 줄만 그린다
        while ( list.step() )
        {
            for ( int32 row = list.getBegin(); row < list.getEnd(); ++row )
            {
                const AdminLiveEventView& view = listView[static_cast<size_t>( row )];
                const ScopedEditorID      idScope( view._definitionJSON.c_str() );
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "Edit" ) } ) )
                    _eventJSONText = view._definitionJSON; // 고쳐서 다시 올린다(같은 id 는 덮어쓴다)
                ImGui::SameLine();
                ImGui::TextUnformatted( view._definitionJSON.c_str() );
            }
        }
        EditorWidgets::drawTextFieldMultiline( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "EventJson" ), "Event JSON" ), _eventJSONText, 6 );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _memoText.empty() || _eventJSONText.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "SetLiveEvent" ) } ) )
                session.requestSetLiveEvent( _eventJSONText, _memoText );
            EditorAutomationTags::record( "admin.liveevent.put" );
        }
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "EventId" ), "Event id" ), _eventIDText, EditorWidth::columns( AdminToolPanelInternal::kMediumFieldColumns ) );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _memoText.empty() || _eventIDText.empty() );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "RemoveLiveEvent" ) } ) )
                session.requestRemoveLiveEvent( _eventIDText, _memoText );
        }
    }

    SW_EDITOR_PANEL( AdminToolPanel, AdminToolPanel::kPanelID, EditorPanelCategory::Custom, Extension );
} // namespace sw::editor
