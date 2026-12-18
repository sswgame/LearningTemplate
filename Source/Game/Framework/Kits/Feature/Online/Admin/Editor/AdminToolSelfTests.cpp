/**
 * @file AdminToolSelfTests.cpp
 * @brief GM 도구 확장의 에디터 자체 테스트입니다. 확장 서브시스템이 에디터 범위에 걸리는지, 메모리 제공자로 조회 · 지급 · 회수 · 제재 · 감사 열람이 돌고 규칙(메모 필수, 잔액 부족, 등급)이 지켜지는지 확인합니다.
 */
#include "pch.h"

#include "Editor/Common/EditorSelfTestCase.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/AdminToolSubsystem.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( AdminToolSelfTests )

    namespace
    {
        struct AdminToolSelfTestsInternal
        {
            static int64 findGold( const AdminReply& lookup )
            {
                for ( const LedgerBalance& balance : lookup._listBalance )
                {
                    if ( balance._assetID.getText() == "cur.gold" )
                        return balance._amount;
                }
                return 0;
            }

            /** @brief 확장 서브시스템이 에디터 범위에 걸렸는지 확인합니다. 패널 그리기는 `panels.everyPanelDraws` 가 등록된 모든 패널에 대해 본다. */
            static test::TestStep runSubsystemBound( test::TestStepContext& context )
            {
                if ( context.expect( editor::isEditorShellActive(), "no editor context" ) )
                    context.expect( findSubsystem<AdminToolSubsystem>() != nullptr, "the extension subsystem AdminToolSubsystem is not bound in the editor scope" );
                return test::TestStep::Done;
            }

            /** @brief 메모리 제공자로 한 바퀴를 돌립니다. 지급이 잔액에 반영되고, 메모가 없으면 거절되고, 잔액보다 큰 회수는 거절되고, 감사 줄이 쌓여야 합니다. */
            static test::TestStep runFakeRoundTrip( test::TestStepContext& context )
            {
                AdminToolSubsystem session; // 패널이 쓰는 세션과 따로 둔다
                const AccountID    playerID = FakeAdminProvider::kSeedPlayerID;

                session.requestLookup( playerID );
                context.expect( session.hasLookup() && AdminToolSelfTestsInternal::findGold( session.getLookup() ) == 100, "seed account should start with 100 gold" );

                session.requestAdjust( playerID, "cur.gold", 50, false, "" );
                context.expect( session.getLastResult().hasError( OnlineError::kInvalidRequest ), "a grant without a memo must be rejected" );
                session.requestAdjust( playerID, "cur.gold", 50, false, "selftest" );
                context.expect( session.getLastResult() == AdminResult::Ok && AdminToolSelfTestsInternal::findGold( session.getLookup() ) == 150,
                                "a grant should raise the refreshed balance" );
                session.requestAdjust( playerID, "cur.gold", -1000, false, "selftest" );
                context.expect( session.getLastResult().hasError( OnlineError::kInsufficientFunds ), "a revoke above the balance must be rejected" );

                session.requestSanction( playerID, ServiceSanctionKind::ChatMute, 600, "gm.notice", "selftest" );
                context.expect( session.getLastResult() == AdminResult::Ok && session.getLookup()._sanction._arrUntil[ServiceSanctionKind::ChatMute] != UnixMilliseconds{}, "a chat mute should be set" );

                session.requestAudit( "" );
                context.expect( session.getAuditRows().size() == 2, "the grant and the sanction should be in the audit log" );

                session.getFakeProvider().setActingRole( AdminRole::Viewer );
                session.requestAdjust( playerID, "cur.gold", 1, false, "selftest" );
                context.expect( session.getLastResult().hasError( OnlineError::kForbidden ), "a viewer must not be able to grant" );
                return test::TestStep::Done;
            }

            /**
             * @brief 이름 · 비밀번호 설정 화면의 규칙을 확인합니다 — 이름 · 비밀번호가 비면 연결 단계까지 가지 않고(로그인한 척하지 않는다),
             *        둘 다 있으면 로그인 도우미가 받아 연결 단계로 가며 포트 없는 주소는 거기서 거절되어 메모리 제공자로 돌아온다(네트워크 없이 확인하려고 일부러 포트를 뺐다).
             */
            static test::TestStep runCredentialsHandoff( test::TestStepContext& context )
            {
                AdminToolSubsystem session;
                context.expect( session.connectWithLogin( "nohost", "editor", "", "pw" ).has_value() == false &&
                                    session.getConnection().getState() == AdminToolConnectionState::Disconnected,
                                "an empty account name must not reach the connection step" );
                context.expect( session.connectWithLogin( "nohost", "editor", "gm", "" ).has_value() == false &&
                                    session.getConnection().getState() == AdminToolConnectionState::Disconnected,
                                "an empty password must not reach the connection step" );

                const bool bConnected = session.connectWithLogin( "nohost", "editor", "gm", "pw" ).has_value();
                context.expect( bConnected == false && session.getConnection().getState() == AdminToolConnectionState::Failed,
                                "an address without a port is refused at the connection step, after the login helper took the credentials" );
                context.expect( session.getConnection().getLogin().getState() == AccountGMLoginState::Idle, "the login waits for a ready connection" );
                context.expect( session.getProvider().isLive() == false, "a failed connection falls back to the in-memory provider" );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_EDITOR_SELF_TEST( admin, subsystemBound, &AdminToolSelfTestsInternal::runSubsystemBound )
    SW_EDITOR_SELF_TEST( admin, fakeRoundTrip, &AdminToolSelfTestsInternal::runFakeRoundTrip )
    SW_EDITOR_SELF_TEST( admin, credentialsHandoff, &AdminToolSelfTestsInternal::runCredentialsHandoff )

    SW_TEST_FILE_END()
} // namespace sw::editor
