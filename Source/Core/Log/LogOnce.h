/**
 * @file LogOnce.h
 * @brief "같은 일은 한 번만 알린다" 경고의 상태입니다. 상태는 범위(scope)에 속하고, 범위를 새로 열면 지금까지 알린 키를 잊습니다.
 * @details 함수 안 정적 집합으로 "한 번만"을 지키면 그 상태가 프로세스 끝까지 남습니다. 그러면 같은 테스트가 혼자 돌 때는 경고를 내고 다른 테스트
 *          뒤에 돌 때는 내지 않아, 로그를 세는 판정(`CaseLogJudge`)의 결과가 테스트 순서에 따라 바뀝니다. 상태를 여기 한 곳에 두고 테스트 하니스가
 *          케이스마다 `clearClaims` 를 불러 범위를 케이스로 맞춥니다. 게임 · 에디터 · 서버는 범위를 열지 않으므로 프로세스가 하나의 범위입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"

namespace sw
{
    /**
     * @enum LogOnceKind
     * @brief "한 번만" 경고의 종류입니다. 종류마다 키 공간이 따로라 서로 다른 종류의 같은 키가 겹치지 않습니다.
     */
    enum class LogOnceKind : uint8
    {
        SkippedField,       ///< 바이너리 엄격 읽기가 타입에 없는 필드를 건너뜀(타입 × 필드 이름 해시)
        UnreadableField,    ///< 바이너리 엄격 읽기가 읽지 못한 필드를 건너뜀(타입 × 필드)
        UnknownEnumerator,  ///< 저장된 열거자 이름을 모름(열거형 × 열거자 이름 해시)
        BusMessageRejected, ///< 서버 버스가 받은 메시지를 읽지 못해 버림(타입 × 결과 × 받은 버전)
        PushRelayRejected,  ///< 릴레이한 푸시를 이 빌드가 변환하지 못해 버림(열거형 × 열거자 × 이유)
        NameCaseMismatch,   ///< 데이터의 이름이 코드의 철자와 대소문자만 다름(적힌 철자 × 정본 철자, `hashed_string::matchesWrittenName`)
        CallSite,           ///< `SW_LOG_ERROR_ONCE` · `SW_LOG_WARNING_ONCE` — 호출 지점(파일 × 줄)마다 한 번
        Count
    };

    /**
     * @class OnceKeySet
     * @brief "이 키는 이미 알렸다" 집합 하나입니다(여러 스레드가 함께 부른다). `LogOnce` 의 종류마다 하나씩 들고, 지울 때가 따로 있는 주인(캐시를 비우면 다시 알리는
     *        메시 캐시 · 폰트 서비스 · 렌더 확장 등록부)은 이것을 직접 든다 — 같은 모양의 집합 · 잠금을 주인마다 다시 만들지 않는다.
     * @details 키는 이름들의 해시다(`LogOnce::tryClaim` 과 같은 이유 — 겹치면 알림 한 줄이 사라질 뿐이다).
     */
    class SW_API OnceKeySet
    {
    public:
        /** @brief @p key 를 처음 받으면 true 이고 받은 것으로 적습니다. */
        [[nodiscard]] bool tryClaim( uint64 key );
        /** @brief 받은 키를 모두 잊습니다(다음 알림이 다시 나간다). */
        void clear();
        /** @brief 받은 키 수입니다. */
        [[nodiscard]] size_t getCount() const;

    private:
        mutable mutex                        _mutex;
        unordered_set<uint64> _uniqueClaimed SW_GUARDED_BY( _mutex );
    };

    /**
     * @class LogOnceClaims
     * @brief 종류마다 알린 키와 `tryClaim` 을 부른 횟수입니다. 로그 백엔드가 하나를 들고(`ILogBackend::findOnceClaims`) 백엔드와 함께 사라집니다.
     * @details 엔진에서는 로거 서브시스템의 백엔드가 들어, 기동 뒤 자란 집합이 엔진 종료의 누수 보고 전에 돌아간다(언리얼 엔진 서브시스템이 상태를 드는 모양).
     */
    class SW_API LogOnceClaims
    {
    public:
        /** @brief `LogOnce::tryClaim` 의 몸통입니다. */
        [[nodiscard]] bool tryClaim( LogOnceKind kind, uint64 key );
        /** @brief `LogOnce::getAttemptCount` 의 몸통입니다. */
        [[nodiscard]] uint64 getAttemptCount( LogOnceKind kind ) const;
        /** @brief 모든 종류의 알린 키를 잊습니다. 부른 횟수는 남깁니다. */
        void clear();

    private:
        static constexpr size_t kKindCount = static_cast<size_t>( LogOnceKind::Count );

        OnceKeySet     _arrClaimed[kKindCount];
        atomic<uint64> _arrAttemptCount[kKindCount]{}; ///< `tryClaim` 을 부른 횟수 — `clear` 가 지우지 않는다
    };

    /**
     * @struct LogOnce
     * @brief 종류와 키마다 범위 안에서 처음인지 답합니다. 여러 스레드가 함께 부릅니다. 상태는 전역 로그 백엔드의 것(`LogOnceClaims`)입니다.
     */
    struct SW_API LogOnce
    {
        /**
         * @brief 이번 범위에서 @p kind 의 @p key 를 처음 알리는 것이면 true 이고, 그 키를 알린 것으로 적습니다. 부른 횟수는 `getAttemptCount` 가 센다.
         * @details 키는 호출자가 이름들의 해시로 만든 값이라 서로 다른 일이 같은 키로 겹치면 두 번째 알림이 사라진다. 그 대가는 알림 한 줄이고 기능은 틀리지 않으므로
         *          원문 키를 두지 않는다(원문 키는 거절이 쏟아지는 길에서 문자열을 만들어야 한다). 결과를 바꾸는 판정에는 쓰지 않는다.
         *          상태를 든 백엔드가 없으면(백엔드가 서기 전 · 엔진 종료 뒤) 기억할 곳이 없어 늘 true 다.
         */
        [[nodiscard]] static bool tryClaim( LogOnceKind kind, uint64 key );
        /**
         * @brief `tryClaim` 을 @p kind 로 부른 횟수입니다(처음이 아니라 알리지 않은 것도 셉니다). 거절 · 버림을 세는 지표로 씁니다.
         * @details 전역 백엔드가 사는 동안 쌓이고 `clearClaims` 가 지우지 않는다 — 범위를 새로 열어도 센 횟수는 남는다. 백엔드가 없으면 0 이다.
         */
        [[nodiscard]] static uint64 getAttemptCount( LogOnceKind kind );
        /** @brief 새 범위를 엽니다 — 모든 종류의 알린 키를 잊습니다. 테스트 하니스가 케이스마다 부릅니다. */
        static void clearClaims();
        /** @brief 호출 지점의 키입니다(파일 경로 해시 × 줄). `SW_LOG_*_ONCE` 가 `CallSite` 종류의 키로 쓴다. */
        [[nodiscard]] static constexpr uint64 makeSiteKey( const utf8* pFile, size_t fileLength, int32 line ) noexcept
        {
            return Hasher{}.add( string_view( pFile, fileLength ), TextCase::Exact ).add( line ).finish();
        }
    };
} // namespace sw

/**
 * @brief 이 호출 지점에서 처음 부를 때만 Error 를 남깁니다. 프레임마다 도는 길의 "필수 서비스 없음" 처럼 같은 줄이 쏟아질 곳에 씁니다.
 * @details 호출 지점마다 정적 플래그를 두지 않고 `LogOnce` 의 범위 상태(스레드 안전, 테스트 케이스마다 초기화)를 쓴다. 인자는 `SW_LOG_ERROR_ID` 와 같다.
 */
#define SW_LOG_ERROR_ONCE_ID( id, ... )                                                                                                         \
    do                                                                                                                                          \
    {                                                                                                                                           \
        if ( ::sw::LogOnce::tryClaim( ::sw::LogOnceKind::CallSite, ::sw::LogOnce::makeSiteKey( __FILE__, sizeof( __FILE__ ) - 1, __LINE__ ) ) ) \
            SW_LOG_ERROR_ID( id, __VA_ARGS__ );                                                                                                 \
    } while ( 0 )
/**
 * @brief 이 호출 지점 × @p name 마다 한 번 Error 를 남깁니다. 프레임마다 도는 길이 장면 · 자원 이름에 따라 실패할 때, 호출 지점당 한 번(`SW_LOG_ERROR_ONCE_ID`)이면 두 번째 이름이
 *        가려지므로 이름별로 한 번씩 알립니다.
 * @param name `data()` 와 `size()` 를 가진 이름(`string` · `string_view`)입니다. 나머지 인자는 `SW_LOG_ERROR_ID` 와 같습니다.
 */
#define SW_LOG_ERROR_ONCE_FOR_ID( id, name, ... )                                                                              \
    do                                                                                                                         \
    {                                                                                                                          \
        if ( ::sw::LogOnce::tryClaim( ::sw::LogOnceKind::CallSite,                                                             \
                                      ::sw::Hasher{}                                                                           \
                                          .add( ::sw::LogOnce::makeSiteKey( __FILE__, sizeof( __FILE__ ) - 1, __LINE__ ) )     \
                                          .add( ::sw::string_view( ( name ).data(), ( name ).size() ), ::sw::TextCase::Exact ) \
                                          .finish() ) )                                                                        \
            SW_LOG_ERROR_ID( id, __VA_ARGS__ );                                                                                \
    } while ( 0 )
/** @brief `SW_LOG_ERROR_ONCE_ID` 의 Warning 판입니다. */
#define SW_LOG_WARNING_ONCE_ID( id, ... )                                                                                                       \
    do                                                                                                                                          \
    {                                                                                                                                           \
        if ( ::sw::LogOnce::tryClaim( ::sw::LogOnceKind::CallSite, ::sw::LogOnce::makeSiteKey( __FILE__, sizeof( __FILE__ ) - 1, __LINE__ ) ) ) \
            SW_LOG_WARNING_ID( id, __VA_ARGS__ );                                                                                               \
    } while ( 0 )
