/**
 * @file AdminToolSubsystem.h
 * @brief GM 도구 패널의 상태입니다. 제공자에게 명령을 보내고 응답(조회 결과, 감사 줄, 마지막 결과)을 보관합니다. ImGui 를 모르므로 화면 없이 테스트합니다.
 * @details 상태를 바꾸는 명령은 멱등 키를 세션이 만들어 보내고(같은 키로 다시 보내면 서버가 처음 응답을 돌려준다), 지급 · 회수 · 제재가 성공하면 그 계정을 다시 조회해 화면의 잔액과 제재를 새로 고친다.
 *          새로 고침은 결과 칸과 상태 줄을 덮지 않는다 — `getLastResult` · `getStatusLine` 은 GM 이 낸 명령의 답이다.
 *          기본 제공자는 서버 없이 도는 메모리 제공자(`FakeAdminProvider`)이고, `useLiveClient` 로 실제 `AdminClient` 를 건다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/DelegateSlot.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorSubsystem.h"

#include "GameFramework/Kits/Feature/Online/Admin/Editor/AdminToolConnection.h"
#include "GameFramework/Kits/Feature/Online/Admin/Editor/IAdminCommandProvider.h"
#include "GameFramework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"

namespace sw::editor
{
    /**
     * @class AdminToolSubsystem
     * @brief GM 도구 패널 하나가 쓰는 명령 보내기와 결과 보관입니다.
     * @details 이 확장이 기여하는 에디터 서브시스템이다(`SW_EDITOR_SUBSYSTEM`) — 에디터 범위가 소유하고 패널은 `find()` 로 찾는다.
     */
    class AdminToolSubsystem final : public EditorSubsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "AdminToolSubsystem";

        /** @brief 감사 열람이 한 번에 가져오는 줄 수입니다. */
        static constexpr int32 kAuditRequestCount = 20;

        /** @brief 끝 시각이 없는 값입니다(제재 없음 · 끝 없는 기간). */
        static constexpr UnixMilliseconds kNoEnd{};

        /** @brief 계정 id 칸의 진법과 자릿수입니다(64 비트 id 의 16 진 글). */
        static constexpr int32 kHexBase            = 16;
        static constexpr int32 kAccountIDHexDigits = 16;

        /** @brief 프레임마다 `updateConnection` 끝에서 부르는 처리기입니다(로그인을 맡은 쪽이 응답을 꺼내는 자리). */
        using FrameHook = Delegate<void()>;

        /** @brief 계정 이름 · 비밀번호를 받아 로그인을 맡을 쪽이 거는 처리기입니다. 받아들이면 true(계정 키트의 `AccountGMLogin::setCredentials` 가 그 모양이다). */
        using CredentialsHandler = Delegate<bool( string_view loginName, string_view password )>;
        const utf8* getSubsystemName() const override { return kSubsystemName; }
        void        resetToFreshEditor() override;

        AdminToolSubsystem();
        ~AdminToolSubsystem() override;
        /** @brief 에디터 범위에 걸린 이 서브시스템입니다. 프레임 앞 sync 전이면 nullptr 입니다. 패널 View 가 작업 공간 헤더(`EditorService.h`) 없이 찾는 창구다(`docs/agents/EditorUI.md` MVVM). */
        [[nodiscard]] static AdminToolSubsystem* find();
        AdminToolSubsystem( const AdminToolSubsystem& )            = delete; // 활성 제공자가 자기 멤버를 가리킨다
        AdminToolSubsystem& operator=( const AdminToolSubsystem& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) 제공자
        // ------------------------------------------------------------------------------
        /** @brief 메모리 제공자로 되돌립니다. */
        void useFake();
        /** @brief 실제 클라이언트로 보냅니다. @p pClient 는 빌려 쓰며 nullptr 이면 연결 없음(`Unavailable`)입니다. */
        void                   useLiveClient( AdminClient* pClient );
        IAdminCommandProvider& getProvider() { return *_pActive; }
        FakeAdminProvider&     getFakeProvider() { return _fake; }

        /**
         * @brief 서버의 GM 포트(`host:port`)에 연결을 걸고 실제 클라이언트로 보냅니다. 실패하면 메모리 제공자로 돌아가고 그 이유입니다.
         * @details 로그인은 `getConnection().registerLoginHook` 으로 끼운 쪽이 한다(에디터 확장은 계정 키트를 모른다). 연결이 닫혀 있는 동안은 `Unavailable` 응답입니다.
         */
        [[nodiscard]] expected<void> connectLive( string_view address, string_view gameBuild );
        /** @brief 연결을 닫고 메모리 제공자로 돌아갑니다. */
        void disconnectLive();
        /** @brief 프레임 처리기를 겁니다. 칸 주인은 하나다(이미 걸려 있으면 단언) - 구독이 풀리면 빈다. 에디터 확장이 inline 으로 부르므로 이 함수는 헤더에 둔다. */
        [[nodiscard]] Subscription registerFrameHook( FrameHook hook ) { return _onFrame.bind( std::move( hook ) ); }
        /**
         * @brief 계정 이름 · 비밀번호를 넘길 처리기를 겁니다. 에디터 확장은 계정 키트를 include 할 수 없어 로그인은 조립 쪽이 한다 — 조립 쪽은 이 처리기와 `getConnection().registerLoginHook` 을 함께 건다.
         *        칸 주인은 하나다(이미 걸려 있으면 단언) — 구독이 풀리면 빈다.
         */
        [[nodiscard]] Subscription registerCredentialsHandler( CredentialsHandler handler ) { return _onCredentials.bind( std::move( handler ) ); }
        /** @brief 계정 이름 · 비밀번호를 받을 처리기가 걸려 있으면 true 입니다(패널이 이름 · 비밀번호 칸을 보일지 정한다). */
        bool hasCredentialsHandler() const { return _onCredentials.isBound(); }
        /**
         * @brief 계정 이름 · 비밀번호를 처리기에 넘기고 GM 포트에 연결합니다(`connectLive`). 처리기가 없거나 이름 · 비밀번호가 비었거나 처리기가 거절하면 연결하지 않고 false 입니다 — 로그인 없이 연결한 척하지 않는다.
         * @details 비밀번호는 처리기가 받아 보관하는 쪽의 몫이다. 이 세션은 어디에도 복사해 두지 않는다(호출한 패널이 부른 뒤 입력 칸을 지운다).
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
        void requestSanction( AccountID accountID, ServiceSanctionKind kind, int64 durationSeconds, string_view reasonCode, string_view memo );
        /** @brief 감사 기록을 열람합니다. @p subjectPrefix 가 비면 전부입니다. */
        void requestAudit( string_view subjectPrefix );
        /** @brief 열린 신고(@p bOpen) 또는 처리한 신고를 최근 것부터 읽습니다. 성공하면 `getReports` 가 채워집니다. */
        void requestReports( bool bOpen );
        /** @brief 열린 신고를 처리합니다(Resolved 나 Dismissed). 메모가 처리 메모입니다. 성공하면 열린 신고를 다시 읽습니다. */
        void requestResolveReport( string_view reportKey, ServiceReportStatus status, string_view memo );
        /** @brief 점검 창을 겁니다. @p durationSeconds 가 0 이면 해제할 때까지입니다. 음수이거나 끝 시각이 넘치면 보내지 않고 `InvalidRequest` 입니다. */
        void requestSetMaintenance( string_view scope, string_view messageKey, int64 durationSeconds, string_view memo );
        void requestClearMaintenance( string_view scope, string_view memo );
        /** @brief 공지를 올립니다(GM 이 쓴 문구). @p durationSeconds 가 0 이면 내릴 때까지입니다. 음수이거나 끝 시각이 넘치면 보내지 않고 `InvalidRequest` 입니다. */
        void requestPostAnnouncement( uint64 announcementID, string_view text, int32 priority, int64 durationSeconds, string_view memo );
        void requestRemoveAnnouncement( uint64 announcementID, string_view memo );
        /** @brief 라이브 이벤트 정의(JSON)를 읽습니다. 성공하면 `getLiveEvents` 가 채워집니다. */
        void requestLiveEvents();
        /** @brief 라이브 이벤트 정의(JSON) 하나를 올리거나 덮어씁니다. 성공하면 목록을 다시 읽습니다. */
        void requestSetLiveEvent( string_view definitionJSON, string_view memo );
        void requestRemoveLiveEvent( string_view eventID, string_view memo );

        // ------------------------------------------------------------------------------
        // 3) 결과
        // ------------------------------------------------------------------------------
        bool                              hasLookup() const { return _bHasLookup; }
        AccountID                         getLookupAccountID() const { return _lookupAccountID; }
        const AdminReply&                 getLookup() const { return _lookup; }
        const vector<ServiceAuditEntry>&  getAuditRows() const { return _lookupAudit._listAudit; }
        const vector<ServiceReport>&      getReports() const { return _reports._listReport; }
        const vector<AdminLiveEventView>& getLiveEvents() const { return _liveEvents._listLiveEvent; }
        const AdminServiceResult&         getLastResult() const { return _lastResult; }
        uint16                            getLastMethod() const { return _lastMethod; }
        bool                              wasLastReplayed() const { return _bLastReplayed; }
        const string&                     getStatusLine() const { return _statusLine; }
        /** @brief 응답을 받은 명령의 수입니다. */
        int32 getCompletedCount() const { return _completedCount; }
        /** @brief 보냈는데 아직 응답이 없는 명령의 수입니다. */
        int32 getPendingCount() const { return _pendingCount; }

        // ------------------------------------------------------------------------------
        // 4) 입력 칸 해석 · 표시 글 · 기간 계산(화면 없이 테스트하는 규칙)
        // ------------------------------------------------------------------------------
        /** @brief 편집 칸의 16 진 글을 계정 id 로 바꿉니다. 비었거나 16 진이 아니거나 0 이면 false 입니다. */
        [[nodiscard]] static bool parseAccountID( string_view text, AccountID& outAccountID );
        static string             formatAccountID( AccountID accountID );
        static string             formatBalance( const LedgerBalance& balance );
        /** @brief 유닉스 밀리초의 UTC 시각(`HH:MM:SS`)입니다. */
        static string formatClock( UnixMilliseconds time );
        /** @brief 제재 하나의 상태 글입니다(none, permanent, expired, `N s left`). @p now 는 부르는 쪽의 시계입니다. */
        static string formatSanction( UnixMilliseconds until, UnixMilliseconds now );

        /** @brief 지급 · 회수 칸의 양입니다. 칸은 크기만 받습니다(방향은 누른 단추가 정한다). 0 이하면 false 입니다. */
        [[nodiscard]] static bool isAdjustAmountValid( int64 amount ) { return amount > 0; }
        /** @brief 제재를 거는 기간입니다. 0 은 해제 단추의 뜻이라 거는 단추로 보내지 않습니다. */
        [[nodiscard]] static bool isSanctionDurationValid( int64 seconds ) { return seconds > 0; }
        /**
         * @brief 기간(초)을 끝 시각으로 바꿉니다. 0 은 끝 없음(0)입니다.
         * @return 음수이거나 끝 시각이 int64 를 넘으면 false 입니다. 기간 0 과 같은 뜻으로 보내면 "해제" · "끝날 때까지" 가 되어 GM 이 적은 것과 반대다.
         */
        [[nodiscard]] static bool tryMakeEnd( UnixMilliseconds now, int64 durationSeconds, UnixMilliseconds& outEnd );

        /** @brief 상태 줄과 로그의 명령 이름입니다. */
        static const utf8* getMethodName( uint16 method );
        /** @brief 공통 오류 코드 @p errorCode(`OnlineError`)의 이름입니다. 표에 없으면 "Error" 입니다. */
        static const utf8* getErrorName( uint16 errorCode );

    private:
        /** @brief 답을 받을 곳입니다. */
        enum class ReplyRoute : uint8
        {
            Result,  ///< GM 이 낸 명령. 상태 줄 · 결과 칸에 적는다(`onReply`)
            Refresh, ///< 명령 뒤의 새로 고침. 결과 칸과 상태 줄을 덮지 않는다(`onRefreshReply`)
        };
        /** @brief 보낼 명령 하나입니다. */
        struct AdminSendDesc
        {
            uint16            _method{ 0 };
            AdminRequest      _request{};
            NetIdempotencyKey _key{}; ///< 상태를 바꾸는 명령만 새 키(`NetIdempotencyKey::create`), 읽기 · 새로 고침은 빈 키
            ReplyRoute        _route{ ReplyRoute::Result };
        };

        void send( const AdminSendDesc& desc );
        void onReply( const AdminClient::Reply& reply );
        void onRefreshReply( const AdminClient::Reply& reply );
        /** @brief 읽기 명령의 답을 결과 칸에 담습니다. */
        void storeResult( const AdminClient::Reply& reply );
        /** @brief 기간이 틀려 보내지 않은 명령을 결과 칸에 적습니다. */
        void                rejectLocally( uint16 method );
        static AdminRequest makeLookupRequest( AccountID accountID );
        static AdminRequest makeReportsRequest( bool bOpen );
        static string       makeReplyLine( const AdminClient::Reply& reply );

    private:
        FakeAdminProvider                _fake;
        AdminClientProvider              _live;
        IAdminCommandProvider*           _pActive;
        AdminToolConnection              _connection;
        DelegateSlot<CredentialsHandler> _onCredentials;
        DelegateSlot<FrameHook>          _onFrame;
        AdminReply                       _lookup;
        AdminReply                       _lookupAudit;
        AdminReply                       _reports;
        AdminReply                       _liveEvents;
        string                           _statusLine;
        int32                            _completedCount;
        int32                            _pendingCount;
        AccountID                        _lookupAccountID;
        AdminServiceResult               _lastResult;
        uint16                           _lastMethod;
        uint8                            _bHasLookup    : 1;
        uint8                            _bLastReplayed : 1;
    };
} // namespace sw::editor
