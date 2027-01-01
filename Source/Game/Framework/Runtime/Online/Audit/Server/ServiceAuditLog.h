/**
 * @file ServiceAuditLog.h
 * @brief 지울 수 없는 감사 기록입니다. 누가, 언제, 무엇을, 누구에게 했는지와 전후 값을 남깁니다.
 * @details 기록은 효과와 같은 트랜잭션에 "없어야 한다" 조건으로 붙입니다. 그래서 효과만 있고 기록이 없는 일이 생기지 않습니다. 지우는 API 는 없습니다.
 *          - 키는 `<subject>/<시각 16 진 16>/<고유 16 진 32>` 다. subject 는 `acct.<16 진>`, `trade.<16 진>`, `gm.<16 진>` 처럼 키 규칙 문자다.
 *            고유 값은 부르는 쪽이 정한다. 운영 명령(`AdminStoreLogic`)은 요청의 멱등 키, 원격 설정은 판과 키 해시를 넣어 같은 커밋을 다시 하면 같은 키라 두 번째는 Conflict 다.
 *            `ServiceAuditedWrite` 는 쓰기마다 새 난수다. 결과를 모르는 쓰기(Unavailable)를 다시 요청하면 줄이 둘 남는다(효과는 읽은 버전 조건이라 겹쳐 적용되지 않는다).
 *          - 상한을 넘는 줄(전후 2 KiB, 메모 1 KiB)은 자르지 않는다. `stageEntry` 가 트랜잭션을 Invalid 로 만들어 효과까지 커밋되지 않게 한다.
 *          - 보존 기간 정리는 서버 런타임의 예약 작업(`ServiceTTLMonitor`)만 한다. 줄을 넣는 트랜잭션이 TTL 색인 `service_audit_expiry`(`<시각>/<감사 키>`)를 함께 넣어
 *            쓸기가 표 전체를 훑지 않고 기간이 지난 줄만 범위로 읽는다(`makeTTLRule`). 색인 키가 감사 키보다 17 바이트 길어 대상(subject)은 그만큼 짧아야 한다. 게임 코드에는 지우는 경로가 없다. 원장 이동은 분개 자체가 감사 기록이라 따로 적지 않는다.
 *          - 값은 `ServiceAuditEntry` 의 반사 레코드다(판은 그 형식의 `REFLECT( Version )`, 이 빌드가 모르는 칸은 `_unknownProperties` 가 든다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Audit/ServiceAuditEntry.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ServiceTTLRule;

    template <typename TRecord>
    class ServiceRecordTable;
    template <const utf8* kLayout>
    class ServiceKey;

    /** @brief 감사 줄을 쓰고 읽습니다. 쓰기는 트랜잭션에 넣기만 하고, 읽기는 저장소 스레드(`ServiceStoreJob::run` 안)에서 합니다. */
    REFLECT( DevReflect )
    struct SW_GAME_API ServiceAuditLog
    {
        REFLECT_BODY( DevReflect );
        static const ServiceRecordTable<ServiceAuditEntry>& getTable(); ///< "service_audit"
        /** @brief 행위자가 시스템(예약 작업 · 주기 리로드)일 때의 이름입니다. */
        static constexpr const utf8* kSystemInstigator = "system";
        /** @brief 계정의 감사 이름 `acct.<16 진>` 입니다. 행위자(`_instigator`)와 대상(`_subject`)이 같은 모양을 쓴다. */
        static string makeAccountInstigator( uint64 accountID );
        /** @brief 계정 감사 이름의 접두어입니다. 계정 대상 줄만 훑을 때 목록 접두어로 쓴다(거래 · 운영자 · 라이브 운영 줄이 빠진다). */
        static constexpr const utf8* kAccountPrefix = "acct.";
        /** @brief 운영자 행위자 이름 `gm.<16 진>` 입니다. @p operatorID 가 0(없는 계정)이면 시스템이 한 일이라 `kSystemInstigator` 입니다. */
        static string makeOperatorInstigator( uint64 operatorID );
        /** @brief 감사 줄 키 `<대상>/<시각 16 진 16>/<고유 위 16 진><고유 아래 16 진>` 입니다. 대상은 `liveops/<id>` 처럼 '/' 를 담는 경로 칸이다. 시각이 음수인 줄은 `isValidEntry` 가 막는다. */
        static constexpr utf8 kEntryKeyLayout[] = "%p/%t/%x%x";
        using EntryKey                          = ServiceKey<kEntryKeyLayout>;
        /** @brief 감사 표의 TTL 규칙입니다(TTL 색인 + 색인 없는 옛 줄의 백필). 기간은 운영 설정 `_auditRetention` 이 정한다. */
        static ServiceTTLRule makeTTLRule( Duration expireAfter );
        /** @brief 상한, 키 규칙, 동작 코드 문자를 지키는지입니다. */
        static bool isValidEntry( const ServiceAuditEntry& entry );
        /**
         * @brief @p inoutTransaction 에 줄을 넣습니다("없어야 한다" 조건). 줄이 틀리면 트랜잭션이 Invalid 가 되게 넣는다(효과도 커밋되지 않는다).
         * @param uniqueHigh,uniqueLow 같은 대상 · 시각 · 동작의 줄을 가르는 값입니다. 다시 하는 커밋은 같은 값을 준다(줄이 겹치지 않는다). 키의 아래 칸에는 동작이 섞여 들어간다.
         */
        static void stageEntry( ServiceTransaction& inoutTransaction, const ServiceAuditEntry& entry, uint64 uniqueHigh, uint64 uniqueLow );
        /**
         * @brief 권한이 없어 거절한 운영 요청을 감사 줄 하나로 따로 커밋합니다(효과는 없다). 동작 코드는 `<요청 동작>.denied` 이다.
         * @details 고유 값은 새 난수라 같은 요청이 나중에 허락돼도 효과 줄의 키와 겹치지 않는다. 커밋 실패는 경고 로그만 남기고 거절은 그대로다.
         */
        static void commitRejection( IServiceStoreConnection& connection, const ServiceAuditEntry& requestedEntry );
        /**
         * @brief @p subjectPrefix 로 시작하는 줄을 최근 것부터 읽습니다.
         * @param cursor 앞 호출의 @p outNextCursor(처음은 빈 글)
         * @param outNextCursor 더 있을 수 있으면 다음 호출의 커서, 끝이면 빈 글
         */
        [[nodiscard]] static ServiceStoreResult listEntries( IServiceStoreConnection& connection, string_view subjectPrefix, string_view cursor, int32 maxCount,
                                                             vector<ServiceAuditEntry>& outListEntry, string& outNextCursor );

    private:
        /** @brief 줄의 키 `<대상>/<시각 16 진 16>/<고유 16 진 32>` 에서 기록 시각을 읽습니다(보존 기간 쓸기 `ServiceTTLRule` 용). 형식이 틀리면 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool readTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime );
        FUNCTION( TestCallable )
        static const ServiceIndexTable& getExpiryTable(); ///< "service_audit_expiry" — TTL 색인
    };

    /**
     * @class IServiceWriteGuard
     * @brief 운영 쓰기를 허락할지 같은 저장 일 안에서 봅니다(운영자 등급 등). 읽은 레코드는 저장소 입구의 읽기 집합이 커밋 조건으로 건다.
     * @details 등급 확인과 쓰기가 다른 저장 일이면 그 사이에 강등돼도 쓰기가 들어간다(감사 "다음 할 일" 5 번) — 확인을 쓰는 일 안으로 옮기는 자리다.
     */
    class IServiceWriteGuard
    {
    public:
        IServiceWriteGuard()          = default;
        virtual ~IServiceWriteGuard() = default;

        IServiceWriteGuard( const IServiceWriteGuard& )            = delete;
        IServiceWriteGuard& operator=( const IServiceWriteGuard& ) = delete;

        /** @brief 허락하면 Ok, 권한이 없으면 NotFound(허락할 근거가 없다), 읽지 못하면 Unavailable 입니다. */
        [[nodiscard]] virtual ServiceStoreResult validateAllowed( IServiceStoreConnection& connection ) const = 0;
    };

    /**
     * @brief 운영 쓰기를 거는 사람과 그 허락 확인(권한 증명)입니다. 운영 요청 처리기(라이브 운영 · 서버 디렉터리)는 이것을 받아야만 부를 수 있다.
     * @details 기본 생성자가 없어 가드를 적지 않고는 만들 수 없다. 가드가 null 이면 `ServiceAuditedWrite::commit` 이 거절하고 감사 줄을 남긴다.
     */
    struct ServiceOperator
    {
        uint64                               _instigatorID;
        shared_ptr<const IServiceWriteGuard> _pGuard;

        ServiceOperator( uint64 instigatorID, shared_ptr<const IServiceWriteGuard> pGuard )
            : _instigatorID{ instigatorID }
            , _pGuard{ std::move( pGuard ) }
        {
        }
    };

    /** @brief 운영 쓰기 하나의 결과입니다. 값은 응답 오류 코드다(`ServiceAuditedWrite::toErrorCode`). */
    ENUM( Data = "uint16" )
    enum class ServiceAuditedWriteResult : uint8
    {
        Ok          ENUMERATOR( Data = OnlineError::kOk ) = 0,
        NotFound    ENUMERATOR( Data = OnlineError::kNotFound ),    ///< 지울 레코드가 없다
        Forbidden   ENUMERATOR( Data = OnlineError::kForbidden ),   ///< 가드가 허락하지 않았다(그사이 강등 등) — 가드가 없는 쓰기도 여기다. 거절 감사 줄(`<동작>.denied`)을 남긴다
        Busy        ENUMERATOR( Data = OnlineError::kBusy ),        ///< 다른 쓰기와 거듭 부딪혔다(쓰지 않았다 — 다시 하면 된다)
        Unavailable ENUMERATOR( Data = OnlineError::kUnavailable ), ///< 저장소에 닿지 못했다(적용됐는지 모른다)
        Count,
    };

    /**
     * @brief 다른 키트에 넘긴 운영 쓰기(라이브 이벤트 · 점검 · 공지) 하나의 완료입니다. `ILiveEventControl` · `IServerDirectoryControl` 이 함께 쓴다.
     * @details 결과는 GM 응답에 그대로 싣는 공통 범주 코드다(`OnlineError`, 0 = `kOk`). 공통 범주로 내야 일시 장애(`kBusy` · `kUnavailable`)의 재시도 여부가 GM 도구까지 그대로 간다.
     */
    struct ServiceControlCompletion
    {
        static constexpr uint64 kUntrackedRequest = 0; ///< 답을 기다리는 호출이 없는 요청(서버 콘솔)의 태그. 완료로 나오지 않는다

        uint64 _requestTag{ 0 };
        uint16 _errorCode{ 0 };
    };

    /**
     * @struct ServiceAuditedWrite
     * @brief 운영 표(라이브 이벤트 · 점검 · 공지)의 레코드 하나를 쓰거나 지우고 감사 줄을 같은 트랜잭션에 넣는 일입니다.
     * @details 라이브 운영과 서버 디렉터리가 함께 쓴다(읽고 → 버전 조건으로 쓰기/지우기 → 감사 줄). 저장소 스레드에서 `commit` 하나로 돈다.
     */
    struct SW_GAME_API ServiceAuditedWrite
    {
        shared_ptr<const IServiceWriteGuard> _pGuard{}; ///< 필수. 같은 일 안에서 허락을 본다(`ServiceOperator::_pGuard`)
        ServiceAuditEntry                    _auditEntry{};
        ServiceTransaction                   _change{}; ///< 쓰기 하나(표 형식 `put` 또는 `erase`). 커밋이 그 레코드를 읽은 버전을 조건으로 건다
        NetIdempotencyKey                    _auditUnique{ NetIdempotencyKey::create() };

        /**
         * @brief 운영자가 건 쓰기의 감사 칸을 채웁니다 — 가드(`_pGuard`)와 감사 줄의 행위자 · 동작 · 대상 · 메모 · 시각입니다.
         * @details 라이브 운영 · 서버 디렉터리의 운영 요청마다 같은 여섯 줄을 적었다. 전후 상태(`_auditEntry._before` · `_after`)는 부르는 쪽이 이어서 적는다.
         */
        void setOperatorAudit( const ServiceOperator& instigator, string_view action, string_view subject, UnixMilliseconds now, string_view memo = {} );
        /**
         * @brief 가드로 허락을 본 뒤 읽은 버전을 조건으로 쓰거나 지우고 감사 줄을 넣어 커밋합니다. 가드가 읽은 레코드(등급)도 같은 커밋의 조건이다.
         *        그사이 바뀌었으면 등급부터 다시 읽어 다시 한다(`ServiceCommitRunner`).
         */
        [[nodiscard]] ServiceAuditedWriteResult commit( IServiceStoreConnection& connection ) const;
        /** @brief 쓰기 결과를 GM 응답 · 키트 결과에 싣는 공통 범주 코드(`OnlineError`, Ok 는 `kOk`)로 바꿉니다. 운영 쓰기를 거는 키트가 함께 쓴다. */
        [[nodiscard]] static uint16 toErrorCode( ServiceAuditedWriteResult result );
    };
} // namespace sw
