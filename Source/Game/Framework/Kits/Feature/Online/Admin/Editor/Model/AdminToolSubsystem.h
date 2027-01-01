/**
 * @file AdminToolSubsystem.h
 * @brief GM 도구 패널의 상태입니다. 제공자에게 명령을 보내고 응답(조회 결과, 감사 줄, 마지막 결과)을 보관합니다. ImGui 를 모르므로 화면 없이 테스트합니다.
 * @details 상태를 바꾸는 명령은 멱등 키를 세션이 만들어 보내고(같은 키로 다시 보내면 서버가 처음 응답을 돌려준다), 지급 · 회수 · 제재가 성공하면 그 계정을 다시 조회해 화면의 잔액과 제재를 새로 고친다.
 *          새로 고침은 결과 칸과 상태 줄을 덮지 않는다 — `getLastResult` · `getStatusLine` 은 GM 이 낸 명령의 답이다.
 *          기본 제공자는 서버 없이 도는 메모리 제공자(`FakeAdminProvider`)이고, `useServerClient` 로 실제 `AdminClient` 를 건다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/Model/AdminToolConnection.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Editor/Model/IAdminCommandProvider.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @class AdminToolSubsystem
     * @brief GM 도구 패널 하나가 쓰는 명령 보내기와 결과 보관입니다.
     * @details 이 확장이 기여하는 에디터 서브시스템이다(`SW_EDITOR_SUBSYSTEM`) — 에디터 범위가 소유하고 패널은 `findInEditorScope` 로 찾는다.
     */
    REFLECT( DevReflect )
    class AdminToolSubsystem final : public EditorSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "AdminToolSubsystem", MemoryTag::Editor );

        /** @brief 감사 열람이 한 번에 가져오는 줄 수입니다. */
        static constexpr int32 kAuditRequestCount = 20;

        /** @brief 끝 시각이 없는 값입니다(제재 없음 · 끝 없는 기간). */
        static constexpr UnixMilliseconds kNoEnd{};

        /** @brief 계정 id 칸의 진법입니다(64 비트 id 의 16 진 글, 자릿수는 `ServiceKeyUtil::kHexWidth`). */
        static constexpr int32 kHexBase = 16;

        /** @brief 제공자에게서 받아 보관하는 상태입니다. 새 편집기로 되돌릴 때 통째로 비운다 — 칸을 더해도 비우기가 빠지지 않는다. */
        struct Session
        {
            AdminReply         _lookup{};
            AdminReply         _lookupAudit{};
            AdminReply         _reports{};
            AdminReply         _liveEvents{};
            AdminReply         _rollback{};
            AdminRequest       _rollbackRequest{}; ///< 마지막으로 미리 본 조건. 적용은 같은 조건과 요약을 보낸다
            string             _statusLine{};
            AdminServiceResult _lastResult{ AdminResult::Ok };
            AccountID          _lookupAccountID{ kInvalidAccountID };
            int32              _completedCount{ 0 };
            int32              _pendingCount{ 0 };
            uint16             _lastMethod{ 0 };
            bool               _bHasLookup{ false };
        };

        void resetToFreshEditor() override;

        AdminToolSubsystem();
        ~AdminToolSubsystem() override;
        AdminToolSubsystem( const AdminToolSubsystem& )            = delete; // 활성 제공자가 자기 멤버를 가리킨다
        AdminToolSubsystem& operator=( const AdminToolSubsystem& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) 제공자
        // ------------------------------------------------------------------------------
        IAdminCommandProvider& getProvider() { return *_pActive; }
        FakeAdminProvider&     getFakeProvider() { return _fake; }

        /** @brief 연결을 닫고 메모리 제공자로 돌아갑니다. */
        void disconnectServer();
        /**
         * @brief 계정 이름 · 비밀번호를 연결의 로그인(`AccountGMLogin::setCredentials`)에 정하고 서버의 GM 포트(`host:port`)에 연결해 실제 클라이언트로 보냅니다.
         *        이름이나 비밀번호가 비면 연결하지 않고(로그인 없이 연결한 척하지 않는다), 연결에 실패하면 메모리 제공자로 돌아가며 그 이유입니다.
         * @details 비밀번호는 로그인 도우미만 보관하고 응답을 받으면 지운다(호출한 패널이 부른 뒤 입력 칸을 지운다). 연결이 닫혀 있는 동안은 `Unavailable` 응답입니다.
         */
        [[nodiscard]] expected<void> connectWithLogin( string_view address, string_view gameBuild, string_view loginName, string_view password );
        /** @brief 연결을 한 걸음 돌립니다(패널이 프레임마다 부른다). 연결이 없으면 아무것도 하지 않습니다. */
        void                 updateConnection();
        AdminToolConnection& getConnection() { return _connection; }

        // ------------------------------------------------------------------------------
        // 2) 명령. 응답은 제공자가 정한 때에 결과 칸에 들어온다
        // ------------------------------------------------------------------------------
        /** @brief 계정 id 로 조회합니다. 성공하면 `getLookup` 이 채워집니다. */
        void requestLookup( AccountID accountID );
        /** @brief 지급(양수)이나 회수(음수)를 보냅니다. @p bRefund 는 환불 회수이며 잔액이 모자라면 빚으로 남깁니다. */
        void requestAdjust( AccountID accountID, string_view assetID, int64 amount, bool bRefund, string_view memo );
        /** @brief 제재를 겁니다. @p durationSeconds 가 0 이면 해제입니다. 영구 정지(`Ban`)는 양수 길이면 영구입니다. 음수이거나 끝 시각이 넘치면 보내지 않고 `InvalidRequest` 입니다. */
        void requestSanction( AccountID accountID, ServiceSanctionType type, int64 durationSeconds, string_view reasonCode, string_view memo );
        /** @brief 범위(`server.<16진>` · `channel.<16진>` · 대화방 id) 제재를 겁니다. 기간 규칙은 `requestSanction` 과 같습니다. */
        void requestScopedSanction( AccountID accountID, string_view scope, ServiceScopedSanctionType type, int64 durationSeconds, string_view reasonCode, string_view memo );
        /** @brief 채널 운영자를 지정하거나 해제합니다(서버가 Super 만 받습니다). */
        void requestChannelOperator( AccountID accountID, uint32 channelNumber, bool bAssign, string_view memo );
        /** @brief 감사 기록을 열람합니다. @p subjectPrefix 가 비면 전부입니다. */
        void requestAudit( string_view subjectPrefix );
        /** @brief 열린 신고(@p bOpen) 또는 처리한 신고를 최근 것부터 읽습니다. 성공하면 `getReports` 가 채워집니다. */
        void requestReports( bool bOpen );
        /** @brief 열린 신고를 처리합니다(Resolved 나 Dismissed). 메모가 처리 메모입니다. 성공하면 열린 신고를 다시 읽습니다. */
        void requestResolveReport( string_view reportKey, ServiceReportStatus status, string_view memo );
        /** @brief 사용자 제작 콘텐츠를 내립니다. 되돌리지 못합니다. 그 신고는 열린 채 남으므로 처리는 `requestResolveReport` 로 따로 합니다. */
        void requestTakeDownContent( string_view contentKey, string_view memo );
        /** @brief 점검 창을 겁니다. @p durationSeconds 가 0 이면 해제할 때까지입니다. 음수이거나 끝 시각이 넘치면 보내지 않고 `InvalidRequest` 입니다. */
        void requestSetMaintenance( string_view scope, string_view messageKey, int64 durationSeconds, string_view memo );
        void requestClearMaintenance( string_view scope, string_view memo );
        /** @brief 공지를 올립니다(GM 이 쓴 문구). @p durationSeconds 가 0 이면 내릴 때까지입니다. 음수이거나 끝 시각이 넘치면 보내지 않고 `InvalidRequest` 입니다. */
        void requestPostAnnouncement( uint64 announcementID, string_view text, int32 priority, int64 durationSeconds, string_view memo );
        void requestRemoveAnnouncement( uint64 announcementID, string_view memo );
        /** @brief 라이브 이벤트 정의(JSON)를 읽습니다. 성공하면 `getLiveEvents` 가 채워집니다. */
        void requestLiveEvents();
        /** @brief 라이브 이벤트 목록의 다음 쪽을 읽습니다. 다음 쪽이 없으면 보내지 않습니다. */
        void requestLiveEventsNextPage();
        /** @brief 라이브 이벤트 목록에 다음 쪽이 있는지입니다. */
        bool hasMoreLiveEvents() const { return _session._liveEvents._nextCursor.empty() == false; }
        /** @brief 라이브 이벤트 정의(JSON) 하나를 올리거나 덮어씁니다. 성공하면 목록을 다시 읽습니다. */
        void requestSetLiveEvent( string_view definitionJSON, string_view memo );
        void requestRemoveLiveEvent( string_view eventID, string_view memo );
        /** @brief 계정의 최근 @p spanSeconds 초 분개를 되돌리기 전에 미리 봅니다. @p assetID 가 비면 모든 자산입니다. 성공하면 `getRollback` 이 채워집니다. */
        void requestRollbackPreview( AccountID accountID, string_view assetID, int64 spanSeconds );
        /** @brief 미리 본 조건의 다음 쪽(더 앞선 분개)을 읽습니다. 다음 쪽이 없으면 보내지 않습니다. */
        void requestRollbackNextPage();
        /** @brief 미리 본 쪽을 거꾸로 적습니다. 대상이 그사이 바뀌었으면 서버가 `PreviewChanged` 로 거절합니다. */
        void requestRollbackApply( string_view memo );

        // ------------------------------------------------------------------------------
        // 3) 결과
        // ------------------------------------------------------------------------------
        bool                              hasLookup() const { return _session._bHasLookup; }
        const AdminReply&                 getLookup() const { return _session._lookup; }
        const vector<ServiceAuditEntry>&  getAuditRows() const { return _session._lookupAudit._listAudit; }
        const vector<ServiceReport>&      getReports() const { return _session._reports._listReport; }
        const vector<AdminLiveEventView>& getLiveEvents() const { return _session._liveEvents._listLiveEvent; }
        const AdminReply&                 getRollback() const { return _session._rollback; }
        const AdminServiceResult&         getLastResult() const { return _session._lastResult; }
        const string&                     getStatusLine() const { return _session._statusLine; }

        // ------------------------------------------------------------------------------
        // 4) 입력 칸 해석 · 표시 글 · 기간 계산(화면 없이 테스트하는 규칙)
        // ------------------------------------------------------------------------------
        /** @brief 편집 칸의 16 진 글을 계정 id 로 바꿉니다. 비었거나 16 진이 아니거나 0 이면 false 입니다. */
        [[nodiscard]] static bool parseAccountID( string_view text, AccountID& outAccountID );
        static string             formatAccountID( AccountID accountID );
        static string             formatBalance( const LedgerBalance& balance );
        /** @brief 도구가 기간의 시작으로 보내고 남은 제재 시간을 재는 유닉스 시각입니다. 서버와 같은 시계를 읽는다(`DeterministicRunUtil::nowUnixMilliseconds`). */
        static UnixMilliseconds getNow();
        /** @brief 유닉스 밀리초의 UTC 시각(`HH:MM:SS`)입니다. */
        static string formatClock( UnixMilliseconds time );
        /** @brief 제재 하나의 상태 글입니다(none, permanent, expired, `N s left`). @p now 는 부르는 쪽의 시계입니다. */
        static string formatSanction( UnixMilliseconds until, UnixMilliseconds now );

        /** @brief 지급 · 회수 칸의 양입니다. 칸은 크기만 받습니다(방향은 누른 단추가 정한다). 0 이하면 false 입니다. */
        [[nodiscard]] static bool isAdjustAmountValid( int64 amount ) { return amount > 0; }
        /** @brief 제재를 거는 기간입니다. 0 은 해제 단추의 뜻이라 거는 단추로 보내지 않습니다. */
        [[nodiscard]] static bool isSanctionDurationValid( int64 seconds ) { return seconds > 0; }

    private:
        /** @brief 답을 받을 곳입니다. */
        ENUM()
        enum class ReplyRoute : uint8
        {
            Result,  ///< GM 이 낸 명령. 상태 줄 · 결과 칸에 적는다(`onReply`)
            Refresh, ///< 명령 뒤의 새로 고침. 결과 칸과 상태 줄을 덮지 않는다(`onRefreshReply`)
        };
        struct AdminSendDesc;

        /** @brief 계정을 정한 연결을 엽니다(`connectWithLogin` 만 부른다 — 로그인 없는 연결 길을 두지 않는다). */
        [[nodiscard]] expected<void> connectServer( string_view address, string_view gameBuild );
        void                         send( const AdminSendDesc& desc );
        /** @brief @p start 에서 @p durationSeconds 뒤를 @p pEnd 칸에 적어 보냅니다. 기간이 틀리면(`tryMakeEnd`) 보내지 않고 `rejectLocally` 합니다. */
        void sendWithEnd( uint16 method, AdminRequest&& request, UnixMilliseconds AdminRequest::* pEnd, UnixMilliseconds start, int64 durationSeconds );
        void onReply( const AdminClient::Reply& reply );
        void onRefreshReply( const AdminClient::Reply& reply );
        /** @brief 읽기 명령의 답을 결과 칸에 담습니다. */
        void storeResult( const AdminClient::Reply& reply );
        /** @brief 기간이 틀려 보내지 않은 명령을 결과 칸에 적습니다. */
        void                rejectLocally( uint16 method );
        static AdminRequest makeLookupRequest( AccountID accountID );
        static AdminRequest makeReportsRequest( bool bOpen );
        static string       makeReplyLine( const AdminClient::Reply& reply );
        /** @brief 메모리 제공자로 되돌립니다. */
        FUNCTION( TestCallable )
        void useFake();
        /** @brief 실제 클라이언트로 보냅니다. @p pClient 는 빌려 쓰며 nullptr 이면 연결 없음(`Unavailable`)입니다. */
        FUNCTION( TestCallable )
        void useServerClient( AdminClient* pClient );
        /**
         * @brief 기간(초)을 끝 시각으로 바꿉니다. 0 은 끝 없음(0)입니다.
         * @return 음수이거나 끝 시각이 int64 를 넘으면 false 입니다. 기간 0 과 같은 뜻으로 보내면 "해제" · "끝날 때까지" 가 되어 GM 이 적은 것과 반대다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool tryMakeEnd( UnixMilliseconds now, int64 durationSeconds, UnixMilliseconds& outEnd );
        /** @brief 상태 줄과 로그의 명령 이름입니다. */
        FUNCTION( TestCallable )
        static string_view getMethodName( uint16 method );

    private:
        FakeAdminProvider      _fake;
        AdminClientProvider    _live;
        IAdminCommandProvider* _pActive;
        AdminToolConnection    _connection;
        PROPERTY( NoSave )
        Session _session;
    };
} // namespace sw::editor
