/**
 * @file LoginStoreLogic.h
 * @brief 로그인의 저장 부분과, 그 테이블을 다른 키트에 읽어 주는 이름 색인(`AccountNameIndex`) · 외부 연동 조회(`AccountExternalLinks`)입니다. 저장소 스레드에서 `ServiceStoreJob::run` 이 만들어 한 번 쓰고 버립니다. 서비스 상태는 건드리지 않고 `LoginStoreResult` 에 결과를 적습니다.
 * @details 저장소 테이블은 다음과 같고 키는 ASCII 이다.
 *          - `login_account`: 소문자 이름에서 비밀번호 레코드로 가는 테이블이다.
 *          - `login_account_id`: 계정 id(16진)에서 계정 프로필로 가는 테이블이다. 프로필에는 이름 키(없으면 빈 문자열), 표시 이름, 게스트 여부, 탈퇴 예약이 있다.
 *          - `login_session`: 세션 id(16진)에서 세션 레코드로 가는 테이블이다.
 *          - `login_account_session`: 계정 id(16진)에서 현재 세션 id 로 가는 테이블이다. 중복 로그인을 판정하고 교체하는 조건부 쓰기가 여기에서 일어난다.
 *          - `account_guest`: 장치 비밀 다이제스트(16진 64자)에서 계정 id 로 가는 테이블이다.
 *          - `login_external`: `<제공자>/<주체 다이제스트 16진 64자>` 에서 계정 id 로 가는 테이블이다.
 *          - `login_account_external`: `<계정 16진>/<제공자>` 에서 주체 다이제스트로 가는 테이블이다. 연동 목록과 해제에 쓴다.
 *          - `account_deletion`: `<예약 시각 16진>/<계정 16진>` 키이며 지울 순서를 찾는 인덱스이다.
 *          - `login_account_secret`: `<계정 16진>/<제공자>` 에서 연동 비밀(암호화된 refresh token)로 가는 테이블이다. 같은 제공자로 로그인할 때마다 덮어쓴다.
 *          - `account_after_delete`: 계정 16진 키이며 값은 없다. 지운 계정 중 키트 훅(`IAccountDeletionHook`)을 아직 다 돌리지 못한 계정이다. 계정 지우기와 한 트랜잭션에 넣고,
 *            모든 훅이 Ok 를 낸 회차에 지운다.
 *          - `account_after_delete_replay`: 키트 이름에서 그 훅의 다시 돌기 진행(`ServiceBackfillRecord`, 판 · 커서 · 끝 표지)으로 가는 테이블이다. 판이 오른 훅만 쓴다(`replayAccountDeletionHook`).
 *          - `account_backfill`: 백필 이름에서 그 진행(`ServiceBackfillRecord`)으로 가는 테이블이다. 묘비 백필(`tombstone`)이 쓴다.
 *          - `login_revoke_queue`: `<제공자>/<계정 16진>` 에서 암호화된 연동 비밀로 가는 테이블이다. 탈퇴 정리와 연동 해제가 비밀을 여기로 옮기고, 서비스가 제공자에 철회한 뒤 지운다.
 *
 *          레코드는 `ServiceRecordTable` 의 반사 레코드다. 비밀번호, 장치 비밀, 외부 주체는 다이제스트만 저장한다.
 *          같은 계정의 동시 로그인은 `login_account_session` 의 조건부 쓰기로 한쪽만 이기고, 진 쪽은 다시 읽어 이긴 세션을 밀어낸다. 마지막 로그인이 이기는 것이다.
 *          연동은 이름과 외부 주체 레코드를 "없어야 함" 조건으로 넣는다. 이미 다른 계정의 것이면 `AlreadyLinked` 이며, 계정을 자동으로 합치지 않는 것은 사용자가 정한 정책이다.
 *
 *          느린 비밀번호 해시는 여기서 돌지 않는다(감사 O-3) — 이 객체는 `IPasswordHasher` 를 받지 않는다. 비밀번호 로그인은 세 단계다: 읽기(`readLoginChallenge`, 저장소) →
 *          해시(`PasswordHashQueue`, 작업 풀) → 커밋(`passwordLogin`, 저장소). 비밀번호가 있는 계정의 탈퇴도 같은 세 단계다(`readSessionChallenge` → 해시 → `requestDeletion`). 외부 연동도 같은 읽기 · 해시 뒤 `confirmPassword` 로 확인한다. 가입 · 연동은 해시(새 솔트) → 커밋 두 단계이고 해시를 마친 값(`PasswordHashRecord`)을 받는다.
 *          읽기와 커밋 사이가 벌어져도 낙관적 버전 조건이 정합성을 지킨다 — 커밋이 다시 읽은 솔트 · 매개변수가 해시한 것과 같으면 계산한 해시를 그대로 쓰고, 다르면 해시 단계로 돌아간다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginAccountRecord.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionHook.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountExternalLinks.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw
{
    struct ServiceBackfillReport;
    struct ServiceTTLRule;

    enum class ServiceStoreResult : uint8;

    class IServiceStoreConnection;
    class ServiceCommitAttempt;
    class ServiceTransaction;

    /** @brief 철회 대기열의 항목 하나입니다(탈퇴한 계정의 연동 비밀 — 암호화된 채로). */
    struct LoginRevocationEntry
    {
        vector<uint8> _sealedSecret{};
        string        _key{}; ///< 대기열의 키(`<제공자>/<계정 16진>`). 철회가 끝나면 이 키로 지운다
        string        _provider{};
        uint64        _accountID{ 0 };
    };

    template <typename TItem>
    struct ServiceScanPage;

    /** @brief 해시를 마친 새 비밀번호입니다(가입 · 연동 · 매개변수가 바뀐 계정의 다시 해시). 해시 줄이 새 솔트로 계산한다. */
    struct PasswordHashRecord
    {
        PasswordHashParams _hashParams{};
        uint8              _arrHash[LoginConstant::kPasswordHashSize]{};
    };

    /**
     * @brief 비밀번호 로그인의 읽기 단계가 낸 문제입니다 — 무엇을 해시할지(솔트 · 매개변수)와 커밋 조건입니다.
     * @details 없는 이름도 같은 길을 지난다: 설정 매개변수와 빈 솔트로 가짜 문제를 만들어 해시를 한 번 치르고 커밋 단계가 `WrongCredentials` 를 낸다(응답 시간으로 계정 유무가
     *          드러나지 않게). 저장된 해시는 담지 않는다 — 커밋이 다시 읽어 견준다.
     */
    struct PasswordHashChallenge
    {
        string             _nameKey{};
        PasswordHashParams _hashParams{};
        uint8              _bKnownAccount : 1;
        uint8              _bRehash       : 1; ///< 계정의 매개변수가 설정과 다르다 — 해시 단계가 새 솔트 · 설정 매개변수로 한 번 더 계산한다

        PasswordHashChallenge()
            : _bKnownAccount{ SW_FALSE }
            , _bRehash{ SW_FALSE }
        {
        }
    };

    /** @brief 비밀번호 로그인의 해시 단계가 낸 답입니다. */
    struct PasswordHashResult
    {
        uint8              _arrHash[LoginConstant::kPasswordHashSize]{}; ///< 문제의 솔트 · 매개변수로 계산한 해시
        PasswordHashRecord _rehash{};                                    ///< `_bRehash` 문제일 때만 — 새 솔트 · 설정 매개변수로 계산한 해시
        uint8              _bHasRehash : 1;

        PasswordHashResult()
            : _bHasRehash{ SW_FALSE }
        {
        }
    };

    /**
     * @brief 로그인해 있는 세션이 비밀번호를 다시 보이는 증명입니다(탈퇴 · 외부 연동 앞의 재인증). 해시 단계가 푼 문제와 답을 가리킨다(빌려 쓴다). 둘 다 비어 있으면 증명이 없다.
     * @details 비밀번호가 없는 계정(게스트 · 외부 로그인만)은 확인할 비밀이 없어 증명 없이도 된다. 비밀번호가 있는 계정은 증명이 없으면 거절한다.
     */
    struct PasswordProof
    {
        const PasswordHashChallenge* _pChallenge{ nullptr };
        const PasswordHashResult*    _pHashResult{ nullptr };

        [[nodiscard]] bool isPresent() const { return _pChallenge != nullptr && _pHashResult != nullptr; }
    };

    /** @brief (계정, 세션) 한 쌍과 이유입니다. */
    struct LoginSessionRef
    {
        uint64            _accountID{ 0 };
        uint64            _sessionID{ 0 };
        LoginRevokeReason _reason{ LoginRevokeReason::None };
    };

    /** @brief 저장 부분이 서비스에 넘기는 부작용입니다. `applyCompletion` 이 밀려남, 오프라인, 끊김, 온라인, 이벤트 순서로 적용합니다. */
    struct LoginStoreResult
    {
        vector<LoginSessionRef> _listRevoked{};      ///< 이 프로세스에 접속해 있으면 `Revoked` 이벤트를 내고 접속 테이블에서 뺀다
        vector<LoginSessionRef> _listOffline{};      ///< 접속 테이블의 세션이 이것이면 뺀다. 이벤트는 `_listEvent` 가 가진다
        vector<LoginSessionRef> _listDisconnected{}; ///< 접속 테이블의 세션이 이것이면 빼고 `Disconnected` 이벤트를 낸다
        vector<LoginSessionRef> _listOnline{};       ///< 접속 테이블에 넣는다. 같은 계정의 다른 세션이 있으면 그것은 Revoked 가 된다
        vector<LoginEvent>      _listEvent{};
        uint64                  _suspendedAccountID{ 0 }; ///< 자격을 확인했지만 정지라 거절한 계정이다. 이 연결의 이의 신청 자격이 된다
        UnixMilliseconds        _appealExpiry{};          ///< 그 자격이 끝나는 시각
    };

    /**
     * @class LoginStoreLogic
     * @brief 로그인 흐름의 저장 부분입니다. 작업 하나가 도는 동안만 사는 객체입니다.
     */
    class LoginStoreLogic
    {
    public:
        /** @brief 커밋이 "그사이 비밀번호 · 매개변수가 바뀌었다"(`outbHashStale`)고 할 때 읽기 단계부터 다시 하는 상한입니다. 넘으면 `kUnavailable` 이다. */
        static constexpr int32 kMaxHashRestartCount = 4;

        LoginStoreLogic( IServiceStoreConnection& connection, ILoginCrypto& crypto, const LoginLogicDesc& settings, const LoginTicketAuthority& ticketAuthority,
                         LoginStoreResult& outResult );

        /** @brief 가입합니다. @p prepared 는 해시 줄이 새 솔트 · 설정 매개변수로 계산한 비밀번호입니다. 비밀번호 형식은 해시를 맡기기 전에 `validateNewCredential` 이 봤다 — 비밀번호는 저장소 일로 오지 않는다.
         *         @p seedAccountID 가 0 이 아니면 그 id 로 만든다(개발용 시드). 이미 쓰는 id 면 `kInvalidRequest` 다. */
        LoginServiceResult registerAccount( const LoginCredential& credential, const PasswordHashRecord& prepared, uint64* pOutAccountID, uint64 seedAccountID = 0 );
        /** @brief 새 비밀번호를 받는 요청(가입 · 연동)의 이름 · 비밀번호 형식을 봅니다. 해시를 맡기기 전에 서비스 스레드가 부른다(형식 밖 입력에 해시를 치르지 않는다). */
        static LoginServiceResult validateNewCredential( const LoginCredential& credential );
        /** @brief ASCII 영숫자와 `_` 로 된 3~16자 이름을 소문자 키로 바꿉니다. 규칙에 맞지 않으면 false 입니다. 저장소 키와 서비스의 (이름, 주소) 시도 키가 같은 정규형을 쓴다. */
        [[nodiscard]] static bool normalizeLoginName( string_view loginName, string& outKey );
        /**
         * @brief 비밀번호 로그인의 읽기 단계입니다. Ok 면 @p outChallenge 를 해시하고 `passwordLogin` 으로 넘긴다(없는 이름도 Ok 다). 다른 값(저장소 문제)이면 그것이 답이다.
         * @details 매개변수가 바뀐 계정이면 `_bRehash` 를 켠다.
         */
        LoginServiceResult readLoginChallenge( string_view loginName, PasswordHashChallenge& outChallenge );
        /**
         * @brief 비밀번호 로그인의 커밋 단계입니다. 다시 읽은 계정의 솔트 · 매개변수가 문제와 같으면 @p hashResult 의 해시로 확인하고 세션을 엽니다(Conflict 면 다시 읽는다).
         * @param outbHashStale 그사이 비밀번호 · 매개변수가 바뀌어 계산한 해시를 쓸 수 없으면 true — 부른 쪽이 읽기 단계부터 다시 한다(`kMaxHashRestartCount` 안에서).
         */
        LoginServiceResult passwordLogin( const PasswordHashChallenge& challenge, const PasswordHashResult& hashResult, UnixMilliseconds now, LoginGrant& outGrant, bool& outbHashStale );
        /** @brief 장치 비밀로 들어옵니다. 그 장치의 게스트 계정이 없으면 만들고 `_bCreated` 를 켭니다. 비밀은 저장하지 않고 다이제스트만 저장합니다. */
        LoginServiceResult guestLogin( const uint8 ( &arrDeviceSecret )[LoginConstant::kDeviceSecretSize], UnixMilliseconds now, LoginGrant& outGrant );
        /** @brief 제공자가 확인한 주체로 들어옵니다. 연결된 계정이 없으면 만들고 `_bCreated` 를 켜며, 표시 이름은 @p displayNameHint 에서 가져옵니다. */
        LoginServiceResult platformLogin( string_view provider, string_view subject, string_view displayNameHint, const vector<uint8>* pSealedLinkSecret, UnixMilliseconds now,
                                          LoginGrant& outGrant );
        LoginServiceResult resumeSession( const LoginSessionToken& token, UnixMilliseconds now, LoginGrant& outGrant );
        LoginServiceResult validateSession( const LoginSessionToken& token, UnixMilliseconds now, AccountIdentity& outIdentity, LoginRevokeReason* pOutRevokeReason = nullptr );
        LoginServiceResult logout( const LoginSessionToken& token, UnixMilliseconds now );
        void               markDisconnected( uint64 sessionID, UnixMilliseconds now );
        LoginServiceResult revokeAccountSessions( uint64 accountID, LoginRevokeReason reason, UnixMilliseconds now );
        LoginServiceResult issueGameTicket( const LoginSessionToken& token, const hashed_string& serverID, UnixMilliseconds now, NetGameTicket& outTicket );

        /** @brief 세션의 계정에 이름과 비밀번호를 붙여 게스트를 정식 계정으로 바꿉니다. 이 계정에 이미 이름이 있거나 그 이름이 다른 계정의 것이면 `AlreadyLinked` 입니다. */
        LoginServiceResult linkCredential( const LoginSessionToken& token, const LoginCredential& credential, const PasswordHashRecord& prepared, UnixMilliseconds now,
                                           AccountIdentity& outIdentity );
        /** @brief 세션의 계정에 외부 계정을 붙입니다. 그 주체가 다른 계정의 것이거나 이 계정에 그 제공자가 이미 있으면 `AlreadyLinked` 입니다. */
        LoginServiceResult linkPlatform( const LoginSessionToken& token, string_view provider, string_view subject, const vector<uint8>* pSealedLinkSecret, UnixMilliseconds now,
                                         AccountIdentity& outIdentity );
        /** @brief 외부 계정 연결을 해제합니다. 마지막 로그인 수단(이름과 외부 계정의 합이 1)이면 `LastLoginMethod` 입니다. */
        LoginServiceResult unlinkPlatform( const LoginSessionToken& token, string_view provider, UnixMilliseconds now );
        LoginServiceResult listLinks( const LoginSessionToken& token, UnixMilliseconds now, AccountLinkSummary& outSummary );
        /**
         * @brief 로그인해 있는 세션의 비밀번호 재인증(탈퇴 · 외부 연동 앞)의 읽기 단계입니다. 세션을 확인하고, 비밀번호가 있는 계정이면 @p outChallenge 를 풀어 `_bKnownAccount` 를 켭니다. 꺼져 있으면 비밀번호가 없는 계정이라 해시가 필요 없다.
         * @details 풀면 해시하고 `requestDeletion` · `confirmPassword` 의 @p proof 로 넘긴다. 다시 해시하는 일(`_bRehash`)은 하지 않는다.
         */
        LoginServiceResult readSessionChallenge( const LoginSessionToken& token, UnixMilliseconds now, PasswordHashChallenge& outChallenge );
        /**
         * @brief 세션 계정의 비밀번호를 @p proof 로 확인만 합니다(상태는 바꾸지 않는다). 비밀번호가 없는 계정은 Ok 이고, 있는 계정은 증명이 없거나 틀리면 `WrongCredentials` 입니다.
         * @details 외부 연동(`LinkPlatform`)이 제공자 확인 앞에서 쓴다. 해시가 낡았으면 @p outbHashStale 을 켜고 `kUnavailable` 이다.
         */
        LoginServiceResult confirmPassword( const LoginSessionToken& token, const PasswordProof& proof, UnixMilliseconds now, bool& outbHashStale );
        /**
         * @brief 탈퇴를 예약하고 세션을 끊습니다. 유예 시간은 `_deletionGrace` 이며, 유예 안에 다시 로그인해 `cancelDeletion` 으로 취소할 수 있습니다. 이미 예약돼 있으면 그 시각을 반환합니다.
         * @details 비밀번호가 있는 계정은 @p proof 의 해시가 맞아야 한다(없거나 틀리면 `WrongCredentials`). 그사이 비밀번호 · 매개변수가 바뀌었으면 @p outbHashStale 을 켜고 `kUnavailable` 이다 — 부른 쪽이 읽기부터 다시 한다.
         */
        LoginServiceResult requestDeletion( const LoginSessionToken& token, const PasswordProof& proof, UnixMilliseconds now, UnixMilliseconds& outDue, bool& outbHashStale );
        LoginServiceResult cancelDeletion( const LoginSessionToken& token, UnixMilliseconds now );
        /**
         * @brief 예약 시각이 지난 계정을 @p maxCount 개까지 지웁니다. 이름, 프로필, 게스트, 외부 연결, 세션을 지웁니다.
         * @details 원장에는 묘비를 세우고(`LedgerStore::stageAccountDeletion`, 계정 지우기와 한 트랜잭션) 남은 잔액은 소각 분개로 0 으로 만든다(`LedgerStore::burnDeletedAccounts`).
         *          분개 · 감사 기록은 회계 · 분쟁 근거라 보존 기간까지 남긴다. 거기에는 계정 id 만 있고 개인정보는 없다(GDPR 17 조 3 항 (b) · (e) 의 보존 예외).
         *          그 뒤 지운 계정마다 키트 훅 @p listAccountDeletionHook 를 모두 부르고(대기열 `account_after_delete`, 모두 Ok 일 때 뺀다), 원장 잔액을 소각한다.
         *          묘비와 키트 훅보다 먼저 지운 계정도 회차마다 감사 줄 한 쪽(@p maxCount 줄까지)을 훑어 같은 대기열 · 소각에 올린다(`backfillTombstone`, 끝나면 읽기 하나).
         * @return 지운 계정 수입니다. 저장소에 문제가 생기면 그 지점에서 멈춥니다.
         */
        int32 deleteDueAccounts( UnixMilliseconds now, int32 maxCount, const vector<AccountDeletionHookEntry>& listAccountDeletionHook );
        /**
         * @brief 판이 오른 탈퇴 훅(@p listAccountDeletionHook 중 판 2 이상)을 탈퇴를 마친 계정 모두에 한 번 다시 부릅니다. 한 호출은 묘비 한 쪽(@p maxCount 개)까지 부른다.
         * @details 대상은 원장 묘비(`LedgerStore::readDeletedAccounts`)뿐이다. 살아 있는 계정과 유예 중인 탈퇴 예약은 묘비가 없어 부르지 않는다.
         *          묘비보다 먼저 지운 계정은 묘비 백필(`backfillTombstone`)이 묘비를 세우며 대기열로 모든 훅을 부른다.
         *          훅마다 판 있는 백필(`ServiceBackfillRecord`, 진행은 `account_after_delete_replay` 의 키트 이름 줄)이다. 훅이 한 계정이라도 Ok 가 아니면 그 쪽의 진행을 적지 않고
         *          그 결과로 멈춘다(다음 회차가 그 쪽을 처음부터 다시 부른다, 훅은 멱등). 다른 서버가 그사이 진행을 옮겼으면 Conflict 다. 저장소 스레드에서 부른다.
         * @param rollout 순차 배포 창. 판을 처음 본 뒤 이 안에 끝난 바퀴는 다시 돌아, 옛 빌드가 대기열로 옛 판 훅만 부른 탈퇴까지 덮는다
         * @param outReport 판이 오른 훅이 모두 끝 표지를 세웠으면 `_bDone` 이 참이다. 배포 창을 기다리는 훅에서 멈췄으면 `isWaitingForRollout` 이 참이다. 다시 불러도 읽기만 하고 훅을 부르지 않는다.
         */
        [[nodiscard]] static ServiceStoreResult replayAccountDeletionHook( IServiceStoreConnection& connection, const vector<AccountDeletionHookEntry>& listAccountDeletionHook, int32 maxCount,
                                                                           Duration rollout, UnixMilliseconds now, ServiceBackfillReport& outReport );

        /** @brief 서비스가 고른 세션을 다시 읽어, 다른 프로세스가 밀어냈거나 끝난 세션을 `_listRevoked` 에 넣습니다. 저장소에 문제가 있으면 아무도 끊지 않습니다. */
        void refreshSessions( const vector<LoginSessionRef>& listOnline, UnixMilliseconds now );
        /**
         * @brief 키 @p afterKey 뒤의 철회 대기열을 @p maxCount 개까지 키 순서로 읽어 @p outPage 에 둡니다. 키가 깨진 항목은 건너뜁니다.
         * @details 남는 항목(이 서버에 없는 제공자 · 풀 수 없는 비밀 · 제공자에 닿지 못한 철회)은 지워지지 않는다. 늘 처음부터 읽으면 이들이 앞 자리를 채워 뒤 항목은 철회되지 않는다.
         *          그래서 부르는 쪽이 `_nextCursor` 를 들고 다음 읽기를 그 뒤에서 잇는다.
         */
        [[nodiscard]] static ServiceStoreResult listRevocations( IServiceStoreConnection& connection, string_view afterKey, int32 maxCount,
                                                                 ServiceScanPage<LoginRevocationEntry>& outPage );
        /** @brief 세션 표의 TTL 규칙입니다(TTL 색인 `login_session_expiry` + 색인 없는 옛 세션의 백필). 만료가 지난 세션 · 묘비를 지운다 — 지운 세션의 토큰은 이미 쓸 수 없다. */
        static ServiceTTLRule makeSessionTTLRule( Duration expireAfter );
        /** @brief 철회가 끝난 항목을 지웁니다. */
        [[nodiscard]] static ServiceStoreResult removeRevocation( IServiceStoreConnection& connection, string_view key );
        /** @brief 계정 id 의 공개 신원을 반환합니다. 이름 인덱스 `AccountNameIndex` 가 다른 키트의 저장소 작업 안에서 부릅니다. */
        [[nodiscard]] static ServiceStoreResult readIdentity( IServiceStoreConnection& connection, uint64 accountID, AccountIdentity& outIdentity );
        /** @brief 계정이 그 제공자의 그 주체에 연동돼 있는지 읽습니다. `AccountExternalLinks` 가 다른 키트의 저장소 작업 안에서 부릅니다. 연동이 없으면 Ok 와 false 입니다. */
        [[nodiscard]] static ServiceStoreResult readIsLinked( IServiceStoreConnection& connection, ILoginCrypto& crypto, uint64 accountID, string_view provider, string_view subject, bool& outbLinked );
        /** @brief 정식 계정을 이름으로 찾습니다. 정식 계정은 소문자 로그인 이름이 곧 표시 이름입니다. 규칙에 맞지 않는 이름이면 NotFound 를 반환합니다. */
        [[nodiscard]] static ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& connection, string_view displayName, AccountIdentity& outIdentity );

    private:
        /** @brief `_nameKey` 가 채워진 @p inoutChallenge 에 그 이름 계정의 솔트 · 매개변수를 읽어 옵니다. 계정이 없으면 Ok 이고 `_bKnownAccount` 는 꺼져 있습니다. */
        LoginServiceResult readAccountChallenge( PasswordHashChallenge& inoutChallenge );
        /** @brief 신원(기기 비밀 · 제공자 주체)에서 계정을 찾거나 만들어 세션을 여는 로그인(`guestLogin` · `platformLogin`)의 입력입니다. 글은 호출자가 빌려 준다. */
        struct IdentityLogin
        {
            bool                 _bGuest{ false };
            string_view          _key{};                        ///< 신원 → 계정 표(게스트면 `account_guest`, 아니면 `login_external`)의 키
            string_view          _digestHex{};                  ///< 장치 비밀 · 외부 주체의 다이제스트(16진)
            string_view          _provider{};                   ///< 플랫폼만
            string_view          _displayNameHint{};            ///< 플랫폼만
            const vector<uint8>* _pSealedLinkSecret{ nullptr }; ///< 플랫폼만
        };

        /** @brief 두 로그인이 같은 흐름입니다: 신원을 읽어 없으면 계정을 만들고 있으면 제재를 보고, 세션을 열어 커밋합니다. 다른 점(표 · 새 계정의 기록)은 @p identity 가 정한다. */
        LoginServiceResult loginByIdentity( const IdentityLogin& identity, UnixMilliseconds now, LoginGrant& outGrant );
        /** @brief 로그인을 막는 제재(정지, 영구 정지)가 있으면 `AccountSuspended` 와 종료 시각, 사유를 @p outGrant 에 채웁니다. 읽지 못하면 `StoreUnavailable` 입니다. */
        LoginServiceResult evaluateSanction( uint64 accountID, UnixMilliseconds now, LoginGrant& outGrant );

    public:
        /** @brief 걸린 제재를 @p outListSanction 에 채웁니다. */
        LoginServiceResult readSanctions( uint64 accountID, UnixMilliseconds now, vector<AccountSanctionView>& outListSanction );
        /** @brief @p kind 제재의 이의 신청을 신고 목록(종류 `appeal`)에 엽니다. 걸려 있지 않으면 `NotSanctioned`, 횟수를 다 쓰면 `AppealLimitReached` 입니다. */
        LoginServiceResult submitAppeal( uint64 accountID, ServiceSanctionKind kind, string_view text, UnixMilliseconds now );

    private:
        /** @brief 이전 세션을 정책대로 거절하거나 묘비로 바꾸고, 새 세션과 계정에서 세션으로 가는 연결을 @p inoutTransaction 에 붙입니다. */
        LoginServiceResult stageSessionOpen( uint64 accountID, UnixMilliseconds now, ServiceTransaction& inoutTransaction, LoginSessionToken& outToken, UnixMilliseconds& outExpiresAt,
                                             uint64& outReplacedSessionID );
        /**
         * @brief 새 세션을 @p inoutTransaction 에 붙여 커밋하고, 결과(밀려남, 온라인, 이벤트)와 @p outGrant 의 토큰 · 만료 · 밀어낸 세션을 채웁니다.
         * @return 충돌이면 nullopt 이다(부르는 쪽 `ServiceCommitRunner` 가 다시 읽는다). 신원은 부르는 쪽이 채운다.
         */
        [[nodiscard]] optional<LoginServiceResult> commitSessionOpen( uint64 accountID, UnixMilliseconds now, ServiceTransaction& inoutTransaction, ServiceCommitAttempt& attempt, LoginGrant& outGrant );
        /** @brief 계정의 현재 세션을 @p reason 이유의 묘비로 바꾸고 연결을 지우는 쓰기를 붙입니다. 세션이 없으면 아무것도 붙이지 않고 @p outSessionID 는 0입니다. */
        LoginServiceResult stageSessionRevoke( uint64 accountID, LoginRevokeReason reason, UnixMilliseconds now, ServiceTransaction& inoutTransaction, uint64& outSessionID );
        LoginServiceResult deleteAccount( uint64 accountID, string_view deletionKey, UnixMilliseconds now );
        /** @brief 대기열 `account_after_delete` 의 계정을 @p maxCount 개까지 골라 키트 훅을 모두 부르고, 모두 Ok 인 계정을 대기열에서 뺍니다. */
        void runAccountDeletionHook( UnixMilliseconds now, int32 maxCount, const vector<AccountDeletionHookEntry>& listAccountDeletionHook );
        /**
         * @brief 묘비(`ledger_tombstone`)와 키트 훅보다 먼저 지운 계정에 묘비를 세우고 소각 대기 · 탈퇴 훅 대기열에 올립니다. 한 호출은 감사 줄 한 쪽(@p maxCount 줄까지)을 훑는다.
         * @details 그런 계정은 탈퇴 감사 줄(`account.delete`)만 남아 훅 다시 돌기(묘비를 훑는다)가 닿지 못하고, 키트의 레코드(받기만 한 귓속말 채널 · 우편 · 친구)와 원장 잔액이 남았다.
         *          판 있는 백필(`ServiceBackfillRecord`, 진행은 `account_backfill`)이라 한 번 끝나면 읽기 하나다. 프로필이 있는 id 와 묘비가 선 계정은 건너뛴다.
         */
        void backfillTombstone( UnixMilliseconds now, int32 maxCount );

    private:
        ServiceReadSetConnection    _connection; ///< 읽은 레코드(프로필 · 게스트 · 외부 연결)를 다음 커밋의 조건으로 붙인다 — 손으로 `requireVersion` 을 걸지 않는다
        ILoginCrypto&               _crypto;
        const LoginLogicDesc&       _settings;
        const LoginTicketAuthority& _ticketAuthority;
        LoginStoreResult&           _result;
    };

    /**
     * @class AccountExternalLinks
     * @brief 외부 로그인 연동 조회입니다. @p pCrypto 는 빌려 쓰며 주체를 저장할 때와 같은 다이제스트를 계산합니다.
     */
    class SW_KIT_SERVER_API AccountExternalLinks final : public IAccountExternalLinks
    {
    public:
        explicit AccountExternalLinks( ILoginCrypto* pCrypto );

        ServiceStoreResult readIsLinked( IServiceStoreConnection& connection, AccountID accountID, string_view provider, string_view subject, bool& outbLinked ) const override;

    private:
        ILoginCrypto* _pCrypto;
    };

    /**
     * @class AccountNameIndex
     * @brief 계정 이름 인덱스입니다.
     */
    class SW_KIT_SERVER_API AccountNameIndex final : public IAccountNameIndex
    {
    public:
        ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& connection, string_view displayName, AccountIdentity& outIdentity ) const override;
        ServiceStoreResult readIdentity( IServiceStoreConnection& connection, AccountID accountID, AccountIdentity& outIdentity ) const override;
    };
} // namespace sw
