/**
 * @file AdminToolDevCommands.cpp
 * @brief GM 도구의 개발 명령과 감시 값입니다. 패널의 단추가 부르는 세션 함수를 그대로 부릅니다.
 * @details 실제 서버에 붙는 시나리오(`engine/editor/net_pair/admin_live`, 실행기 `online-service-session admin_live`)가 쓴다. 서버 주소와 비밀번호는 실행마다 달라 시나리오에 적지 못하므로 실행기가 표준 입력으로 `admin.connect` 를 보낸다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/Model/AdminToolSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct AdminToolDevCommandsInternal
        {
            static constexpr const utf8* kNoToolReply      = "the GM tool is not loaded";
            static constexpr const utf8* kMemo             = "scenario"; ///< 상태를 바꾸는 명령의 필수 메모
            static constexpr const utf8* kMaintenanceKey   = "maintenance.default";
            static constexpr int32       kMaxChannelNumber = 1000;

            static DevCommandResult runConnect( const vector<string>& listArgument )
            {
                AdminToolSubsystem* const pTool = editor::EditorSubsystem::findSubsystem<AdminToolSubsystem>();
                if ( pTool == nullptr )
                    return DevCommandFailure::make( kNoToolReply );
                const expected<void> opened = pTool->connectWithLogin( listArgument[0], "editor", listArgument[1], listArgument[2] );
                if ( opened.has_value() == false )
                    return DevCommandFailure::make( StringUtil::toString( opened.error() ) );
                return DevCommandReply::ok( "admin.connect: connecting" );
            }

            /** @brief 계정 하나에 거는 명령입니다. */
            static DevCommandResult runAccount( const vector<string>& listArgument )
            {
                AdminToolSubsystem* const pTool = editor::EditorSubsystem::findSubsystem<AdminToolSubsystem>();
                if ( pTool == nullptr )
                    return DevCommandFailure::make( kNoToolReply );
                AccountID accountID = kInvalidAccountID;
                if ( AdminToolSubsystem::parseAccountID( listArgument[1], accountID ) == false )
                    return DevCommandFailure::invalidArguments();
                const string& verb     = listArgument[0];
                const bool    bAccount = listArgument.size() == 2;
                int32         number   = 0;
                if ( verb == "lookup" && bAccount )
                {
                    pTool->requestLookup( accountID );
                }
                else if ( verb == "rollback" && bAccount )
                {
                    pTool->requestRollbackPreview( accountID, {}, constant::time::kSecondsPerHour );
                }
                else if ( verb == "grant" && listArgument.size() == 4 )
                {
                    if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[3], 1, MathUtil::kMaxInt32, number ) == false )
                        return DevCommandFailure::invalidArguments();
                    pTool->requestAdjust( accountID, listArgument[2], number, false, kMemo );
                }
                else if ( verb == "operator" && listArgument.size() == 3 )
                {
                    if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[2], 1, kMaxChannelNumber, number ) == false )
                        return DevCommandFailure::invalidArguments();
                    pTool->requestChannelOperator( accountID, static_cast<uint32>( number ), true, kMemo );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "admin.account: sent" );
            }

            /** @brief 계정과 무관한 운영 명령입니다. */
            static DevCommandResult runService( const vector<string>& listArgument )
            {
                AdminToolSubsystem* const pTool = editor::EditorSubsystem::findSubsystem<AdminToolSubsystem>();
                if ( pTool == nullptr )
                    return DevCommandFailure::make( kNoToolReply );
                const string& verb = listArgument[0];
                if ( listArgument.size() == 2 )
                {
                    if ( verb == "close" )
                        pTool->requestSetMaintenance( listArgument[1], kMaintenanceKey, constant::time::kSecondsPerHour, kMemo );
                    else if ( verb == "open" )
                        pTool->requestClearMaintenance( listArgument[1], kMemo );
                    else if ( verb == "announce" )
                        pTool->requestPostAnnouncement( 1, listArgument[1], 0, constant::time::kSecondsPerHour, kMemo );
                    else
                        return DevCommandFailure::invalidArguments();
                    return DevCommandReply::ok( "admin.service: sent" );
                }
                if ( verb == "events" )
                {
                    pTool->requestLiveEvents();
                }
                else if ( verb == "resave" )
                {
                    if ( pTool->getLiveEvents().empty() )
                        return DevCommandFailure::make( "admin.service: 읽어 둔 이벤트가 없다(admin.service events 먼저)" );
                    const string definitionJSON = pTool->getLiveEvents().front()._definitionJSON; // 답이 목록을 바꾼다
                    pTool->requestSetLiveEvent( definitionJSON, kMemo );
                }
                else if ( verb == "reports" )
                {
                    pTool->requestReports( true );
                }
                else if ( verb == "resolve" )
                {
                    if ( pTool->getReports().empty() )
                        return DevCommandFailure::make( "admin.service: 읽어 둔 신고가 없다(admin.service reports 먼저)" );
                    const string reportKey = pTool->getReports().front()._reportKey; // 답이 목록을 바꾼다
                    pTool->requestResolveReport( reportKey, ServiceReportStatus::Resolved, kMemo );
                }
                else if ( verb == "applyrollback" )
                {
                    pTool->requestRollbackApply( kMemo );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "admin.service: sent" );
            }

            [[nodiscard]] static bool readLoggedIn( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                AdminToolSubsystem* const pTool = editor::EditorSubsystem::findSubsystem<AdminToolSubsystem>();
                if ( pTool == nullptr )
                    return false;
                outValue = pTool->getConnection().getLogin().getState() == RunState::Succeeded ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readOpenReports( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AdminToolSubsystem* const pTool = editor::EditorSubsystem::findSubsystem<AdminToolSubsystem>();
                if ( pTool == nullptr )
                    return false;
                outValue = static_cast<float64>( pTool->getReports().size() );
                return true;
            }

            /** @brief 조회한 계정의 자산 `query._key` 잔액입니다. 조회 전이면 값이 없고, 목록에 없는 자산은 0 입니다. */
            [[nodiscard]] static bool readBalance( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const AdminToolSubsystem* const pTool = editor::EditorSubsystem::findSubsystem<AdminToolSubsystem>();
                if ( pTool == nullptr || pTool->hasLookup() == false )
                    return false;
                const LedgerBalance* const pBalance = VectorUtil::findBy<&LedgerBalance::_assetID>( pTool->getLookup()._listBalance, LedgerAssetID::parseOrEmpty( query._key ) );
                outValue.setNumber( pBalance != nullptr ? static_cast<float64>( pBalance->_amount ) : 0.0 );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( AdminConnect, "admin.connect", "admin.connect <host:port> <account> <password>", "Connect the GM tool to the GM port of a server and log in", &AdminToolDevCommandsInternal::runConnect );
    SW_DEV_COMMAND( AdminAccount, "admin.account", "admin.account lookup <id> | grant <id> <asset> <amount> | rollback <id> | operator <id> <channel>",
                    "Send a GM command for one account (hex id); rollback previews the last hour", &AdminToolDevCommandsInternal::runAccount );
    SW_DEV_COMMAND( AdminServiceControl, "admin.service", "admin.service close <scope> | open <scope> | announce <text> | events | resave | reports | resolve | applyrollback",
                    "Send a GM command that is not about one account (resave and resolve act on the first listed row)", &AdminToolDevCommandsInternal::runService );

    SW_AUTOMATION_WATCH( adminLoggedIn, "Admin.LoggedIn", "1 while the GM tool is logged in to a server", &AdminToolDevCommandsInternal::readLoggedIn, Simulation );
    SW_AUTOMATION_WATCH( adminOpenReports, "Admin.OpenReports", "Reports in the last report list of the GM tool", &AdminToolDevCommandsInternal::readOpenReports, Simulation );
    SW_AUTOMATION_QUERY_WATCH( adminBalance, "Admin.Balance", "Balance of the asset key on the account the GM tool looked up (0 when absent)", &AdminToolDevCommandsInternal::readBalance, false, true, Simulation );
} // namespace sw::editor
