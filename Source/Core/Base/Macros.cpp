#include "pch.h"

#include "Core/Base/Macros.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/LowLevelObserverUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Delegate/Subscription.h"

#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace sw::internal
{
    namespace
    {
        /** @brief 로그가 건 보고자입니다(`registerLowLevelReporter` — 하나, 둘째 등록은 단언). 상수 초기화라 정적 초기화 순서를 타지 않습니다. */
        Subscription::Target<LowLevelReporterSignature, Subscription::Capacity::Single> s_lowLevelReporterTarget{};
        /**
         * @brief 단언 대화상자의 사용자 설정입니다(에디터 환경설정 Editor/Diagnostics). 대화상자는 검사 구성(SW_DO_CHECKS)에만 있지만 설정은 모든 구성에 둔다 —
         *        에디터가 구성마다 다른 길 없이 입히고 읽게 한다. 설정을 읽기 전의 초기화 구간은 이 기본값(띄움 · 기억함)으로 돈다.
         */
        atomic<bool> s_bShowAssertDialog{ true };
        atomic<bool> s_bRememberIgnoredAssertSites{ true };

        struct MacrosInternal
        {
            /** @brief 단언 보고 글의 버퍼 크기입니다 — 식 · 메시지(`kLowLevelMessageCapacity`) · 파일 · 줄을 담는다. */
            static constexpr size_t kAssertTextCapacity = 1024;

            /** @brief 보고 한 줄을 로그 줄과 같은 꼴로 stderr 에 씁니다. id 가 있으면 `[id:…] ` 를 붙인다 — stderr 줄도 로그 판정이 id 로 가른다. */
            static void writeReportLine( LowLevelReportLevel level, const source_location location, const utf8* pMessage, const utf8* pID ) noexcept
            {
                const utf8* pLevel = level == LowLevelReportLevel::Error ? "Error" : "Warning";
                if ( pID != nullptr )
                    LowLevelReportUtil::writeStandardError( "[%s] [id:%s] %s:%u: %s\n", pLevel, pID, location.file_name(), location.line(), pMessage );
                else
                    LowLevelReportUtil::writeStandardError( "[%s] %s:%u: %s\n", pLevel, location.file_name(), location.line(), pMessage );
            }

            /**
             * @brief 넘쳐 바이트로 잘린 글의 끝을 잘림 표지(`constant::log::kTruncatedMarker`)로 바꿉니다. 칸이 표지보다 작으면 그대로 둔다.
             * @details `FormatString::writeTruncatedMarker` 와 같은 규칙이다(표지 자리를 UTF-8 글자 경계까지 물린다). 이 층(Core 0)은 `FormatString.h` 를 include 하지 못해 여기 둔다.
             */
            static void markTruncated( utf8* pBuffer, size_t capacity ) noexcept
            {
                const size_t markerLength = std::strlen( constant::log::kTruncatedMarker );
                if ( capacity <= markerLength )
                    return;
                const size_t kept = CharUtil::floorToUTF8Boundary( pBuffer, capacity - 1 - markerLength );
                std::memcpy( pBuffer + kept, constant::log::kTruncatedMarker, markerLength + 1 );
            }

            /** @brief `printf` 서식을 고정 버퍼에 씁니다(`formatLowLevelMessage` 와 서식을 받는 보고 함수들의 몸통). 넘치면 끝을 잘림 표지로 바꾼다. */
            static void formatMessage( utf8* pBuffer, size_t capacity, const utf8* pFormat, va_list arguments ) noexcept
            {
                const int32 written = static_cast<int32>( std::vsnprintf( pBuffer, capacity, pFormat, arguments ) );
                if ( written < 0 )
                {
                    // 서식 자체가 어긋났다(인코딩 오류 등) — 빈 글로 두면 보고가 의미 없어지므로 사실을 남긴다.
                    (void)std::snprintf( pBuffer, capacity, "(low-level message could not be formatted)" );
                    return;
                }
                if ( static_cast<size_t>( written ) >= capacity )
                    markTruncated( pBuffer, capacity );
            }
        };

#if defined( SW_DO_CHECKS )
        /** @brief 걸린 가로채기 수 — 0 이면 단언이 멈춘다. */
        atomic<int32> s_assertCaptureDepth{ 0 };
        /** @brief 지금까지 가로챈 단언 수. */
        atomic<uint32> s_capturedAssertCount{ 0 };

        /**
         * @brief "이 자리 늘 무시" 로 고른 자리(파일 · 줄)입니다. 넘치면 가장 오래된 자리를 덮는다.
         * @details 파일 글은 복사해 둔다. 부른 자리(`source_location`)의 글 포인터를 들면 핫 리로드로 그 DLL 이 내려간 뒤 다음 단언의 비교가 풀린 메모리를 읽는다.
         */
        struct IgnoredAssertSite
        {
            utf8   _arrFile[constant::file::kMaxPathSize]{};
            uint32 _line{ 0 };
        };

        /** @brief 대화상자 상태입니다. 잠금은 대화상자가 떠 있는 동안 다른 스레드의 단언을 줄 세운다. */
        struct AssertDialogState
        {
            static constexpr uint32 kMaxIgnoredSiteCount = 256;

            std::mutex                                                                  _mutex;
            IgnoredAssertSite                                                           _arrIgnoredSite[kMaxIgnoredSiteCount]{}; ///< Base 층이라 위 층 Core/Container 의 sw::array 를 쓸 수 없다
            uint32                                                                      _ignoredSiteCount{ 0 };
            Subscription::Target<AssertDialogSignature, Subscription::Capacity::Single> _dialogTarget{}; ///< 대화상자 하나(`registerAssertDialog`) — 둘째 등록은 단언

            /** @brief 칸에 남은 자리 수입니다. 넘친 뒤에는 칸 수다(`_ignoredSiteCount` 는 덮어쓴 횟수까지 센다). 잠금을 쥐고 부른다. */
            uint32 getStoredSiteCount() const { return _ignoredSiteCount < kMaxIgnoredSiteCount ? _ignoredSiteCount : kMaxIgnoredSiteCount; }
        };

        /**
         * @brief 단언 대화상자의 설치 칸과 "항상 무시" 자리입니다. 프로세스에 하나이고 `registerAssertDialog` 가 겁니다(토큰이 사라지면 뗀다).
         * @details 단언은 서비스 범위보다 아래 층이라 범위에 맡길 수 없고, 단언 안에서 할당하면 안 되어 지연 생성도 못 한다. 그래서 위의 `s_lowLevelReporterTarget` 와
         *          같은 모양 — 이름공간의 이 한 변수(상수 초기화라 정적 초기화 순서를 타지 않는다)가 소유자이고, 접근자 함수를 두지 않는다.
         */
        AssertDialogState s_dialogState;

        /** @brief 같은 자리인가 — 파일 리터럴 주소는 번역 단위마다 다를 수 있어 글로 비교한다. */
        bool isSameSite( const IgnoredAssertSite& site, const source_location location )
        {
            return site._line == location.line() && std::strcmp( site._arrFile, location.file_name() ) == 0;
        }
#endif
    } // namespace

    // NOLINTNEXTLINE(cert-dcl50-cpp, modernize-avoid-variadic-functions): printf 서식을 `vfprintf` 에 그대로 넘긴다 — 선언의 `SW_PRINTF_FORMAT` 이 인자를 서식과 대조하려면 C 가변 인자여야 한다
    void LowLevelReportUtil::writeStandardError( const utf8* pFormat, ... ) noexcept
    {
        va_list arguments{};
        va_start( arguments, pFormat );
        (void)std::vfprintf( stderr, pFormat, arguments );
        va_end( arguments );
        (void)std::fflush( stderr );
    }

    // NOLINTNEXTLINE(cert-dcl50-cpp, modernize-avoid-variadic-functions): 위 `writeStandardError` 와 같다
    void LowLevelReportUtil::formatLowLevelMessage( utf8* pBuffer, size_t capacity, const utf8* pFormat, ... ) noexcept
    {
        va_list arguments{};
        va_start( arguments, pFormat );
        MacrosInternal::formatMessage( pBuffer, capacity, pFormat, arguments );
        va_end( arguments );
    }

    void LowLevelReportUtil::reportLowLevel( LowLevelReportLevel level, const source_location location, const utf8* pMessage, const utf8* pID ) noexcept
    {
        // Error 는 보고자가 있어도 먼저 동기로 쓴다 — 비동기 로거의 큐는 크래시 직전 메시지를 잃는다(SW_ASSERT 가 멈추기 전에 쓰는 것과 같다).
        const bool bWarning = level == LowLevelReportLevel::Warning;
        if ( bWarning == false )
            MacrosInternal::writeReportLine( LowLevelReportLevel::Error, location, pMessage, pID ); // Fatal 도 stderr 에는 Error 로 쓴다

        const LowLevelReporterFunction pfnReporter = s_lowLevelReporterTarget.get();
        const bool                     bReported   = pfnReporter != nullptr && pfnReporter( level, location, pMessage, pID );
        // 로거가 서기 전이거나 로거가 없는 도구이거나 백엔드가 없다 — 경고를 잃지 않게 stderr 에 남긴다(Error · Fatal 은 위에서 이미 썼다).
        if ( bReported == false && bWarning )
            MacrosInternal::writeReportLine( level, location, pMessage, pID );
    }

    // NOLINTNEXTLINE(cert-dcl50-cpp, modernize-avoid-variadic-functions): 위 `writeStandardError` 와 같다
    void LowLevelReportUtil::reportLowLevelFormat( LowLevelReportLevel level, const source_location location, const utf8* pID, const utf8* pFormat, ... ) noexcept
    {
        utf8    arrMessage[kLowLevelMessageCapacity];
        va_list arguments{};
        va_start( arguments, pFormat );
        MacrosInternal::formatMessage( arrMessage, kLowLevelMessageCapacity, pFormat, arguments );
        va_end( arguments );
        reportLowLevel( level, location, arrMessage, pID );
    }

    // NOLINTNEXTLINE(cert-dcl50-cpp, modernize-avoid-variadic-functions): 위 `writeStandardError` 와 같다
    bool LowLevelReportUtil::reportLowLevelAssert( const utf8* pExpression, const source_location location, const utf8* pFormat, ... ) noexcept
    {
        utf8    arrMessage[kLowLevelMessageCapacity];
        va_list arguments{};
        va_start( arguments, pFormat );
        MacrosInternal::formatMessage( arrMessage, kLowLevelMessageCapacity, pFormat, arguments );
        va_end( arguments );

        utf8 arrText[MacrosInternal::kAssertTextCapacity];
        (void)std::snprintf( arrText, sizeof( arrText ), "ASSERT failed\nExpression : %s\nMessage    : %s\nFileName   : %s\nLine       : %u", pExpression, arrMessage, location.file_name(),
                             location.line() );
        reportLowLevel( LowLevelReportLevel::Error, location, arrText, SW_ASSERT_LOG_ID );
#if defined( SW_DO_CHECKS )
        return AssertUtil::tryCaptureAssert() == false && AssertUtil::shouldBreakOnAssert( pExpression, arrMessage, location );
#else
        return false; // 배포본은 멈추지 않고 계약이 깨진 순간만 남긴다(`SW_LOG_ASSERT` 와 같다)
#endif
    }

    void LowLevelReportUtil::reportContractViolation( const utf8* pSubject, ContractViolation violation ) noexcept
    {
        const utf8* const pViolation = violation == ContractViolation::DuplicateEntry ? "Entry is already registered" : "Required value is missing";
        utf8              arrText[kLowLevelMessageCapacity];
        formatLowLevelMessage( arrText, kLowLevelMessageCapacity, "%s: %s", pViolation, pSubject );
#if defined( SW_DO_CHECKS )
        if ( AssertUtil::tryCaptureAssert() )
        {
            // 단언 가로채기를 건 테스트(`ScopedAssertCapture`)만 멈추지 않고 개수를 센다 — 가로채기는 검사 구성(SW_DO_CHECKS)에만 있다
            reportLowLevel( LowLevelReportLevel::Error, source_location::current(), arrText, SW_ASSERT_LOG_ID );
            return;
        }
#endif
        reportFatal( arrText );
    }

    void LowLevelReportUtil::reportFatal( const utf8* pMessage, const source_location location ) noexcept
    {
        reportLowLevel( LowLevelReportLevel::Fatal, location, pMessage ); // stderr 동기 + 로그 줄 · 백엔드 비우기(`forwardLowLevelReport`)
        std::abort();
    }

    // NOLINTNEXTLINE(cert-dcl50-cpp, modernize-avoid-variadic-functions): 위 `writeStandardError` 와 같다
    void LowLevelReportUtil::reportFatalFormat( const source_location location, const utf8* pFormat, ... ) noexcept
    {
        utf8    arrMessage[kLowLevelMessageCapacity];
        va_list arguments{};
        va_start( arguments, pFormat );
        MacrosInternal::formatMessage( arrMessage, kLowLevelMessageCapacity, pFormat, arguments );
        va_end( arguments );
        reportFatal( arrMessage, location );
    }

    Subscription LowLevelObserverUtil::registerLowLevelReporter( LowLevelReporterFunction pfnReporter ) noexcept
    {
        return s_lowLevelReporterTarget.bind( pfnReporter );
    }

    LowLevelReporterSuspension LowLevelObserverUtil::suspendLowLevelReporter() noexcept
    {
        return LowLevelReporterSuspension{ s_lowLevelReporterTarget };
    }

    void AssertUtil::setAssertDialogParams( bool bShowDialog, bool bRememberIgnoredSites ) noexcept
    {
        s_bShowAssertDialog.store( bShowDialog, std::memory_order_release );
        s_bRememberIgnoredAssertSites.store( bRememberIgnoredSites, std::memory_order_release );
    }

    bool AssertUtil::isAssertDialogShown() noexcept
    {
        return s_bShowAssertDialog.load( std::memory_order_acquire );
    }

    bool AssertUtil::isIgnoredAssertSiteRemembered() noexcept
    {
        return s_bRememberIgnoredAssertSites.load( std::memory_order_acquire );
    }

#if defined( SW_DO_CHECKS )
    void AssertUtil::printAssertFailure( const utf8* pExpression, const source_location location, const utf8* pFunction ) noexcept
    {
        LowLevelReportUtil::writeStandardError( "\n[SW_ASSERT] %s\n  at %s:%u\n  in %s\n", pExpression, location.file_name(), location.line(), pFunction );
    }

    bool AssertUtil::tryCaptureAssert() noexcept
    {
        if ( s_assertCaptureDepth.load( std::memory_order_acquire ) <= 0 )
            return false;
        s_capturedAssertCount.fetch_add( 1, std::memory_order_acq_rel );
        return true;
    }

    void AssertUtil::beginAssertCapture() noexcept
    {
        s_assertCaptureDepth.fetch_add( 1, std::memory_order_acq_rel );
    }

    void AssertUtil::endAssertCapture() noexcept
    {
        s_assertCaptureDepth.fetch_sub( 1, std::memory_order_acq_rel );
    }

    uint32 AssertUtil::getCapturedAssertCount() noexcept
    {
        return s_capturedAssertCount.load( std::memory_order_acquire );
    }

    Subscription LowLevelObserverUtil::registerAssertDialog( AssertDialogFunction pfnDialog ) noexcept
    {
        // 잠금 밖에서 건다 — 이중 등록 단언이 `shouldBreakOnAssert` 를 지나며 같은 잠금을 잡는다.
        AssertDialogState& state        = s_dialogState;
        Subscription       registration = state._dialogTarget.bind( pfnDialog );
        if ( registration.isActive() )
        {
            const std::scoped_lock<std::mutex> lock{ state._mutex };
            state._ignoredSiteCount = 0; // 새 주인의 대화상자는 앞 실행의 "항상 무시" 를 물려받지 않는다
        }
        return registration;
    }

    bool AssertUtil::hasAssertDialog() noexcept
    {
        return s_dialogState._dialogTarget.get() != nullptr;
    }

    uint32 AssertUtil::getIgnoredAssertSiteCount() noexcept
    {
        AssertDialogState&                 state = s_dialogState;
        const std::scoped_lock<std::mutex> lock{ state._mutex };
        return state.getStoredSiteCount();
    }

    void AssertUtil::clearIgnoredAssertSites() noexcept
    {
        AssertDialogState&                 state = s_dialogState;
        const std::scoped_lock<std::mutex> lock{ state._mutex };
        state._ignoredSiteCount = 0;
    }

    bool AssertUtil::shouldBreakOnAssert( const utf8* pExpression, const utf8* pMessage, const source_location location ) noexcept
    {
        // 대화상자 구현 안에서 난 단언은 이 스레드가 이미 쥔 잠금(비재귀)을 다시 잡아 교착한다. 묻지 않고 멈춘다.
        thread_local bool t_bInDialog = false;
        if ( t_bInDialog )
            return true;

        AssertDialogState&                 state = s_dialogState;
        const std::scoped_lock<std::mutex> lock{ state._mutex };
        const AssertDialogFunction         pfnDialog = state._dialogTarget.get();
        if ( pfnDialog == nullptr )
            return true;
        const uint32 storedCount = state.getStoredSiteCount();
        for ( uint32 index = 0; index < storedCount; ++index )
        {
            if ( isSameSite( state._arrIgnoredSite[index], location ) )
                return false;
        }
        // 설정에서 껐으면 대화상자 없이 멈춘다(대화상자를 걸지 않은 실행과 같다). 이미 "늘 무시" 로 고른 자리는 위에서 계속 넘긴다.
        if ( isAssertDialogShown() == false )
            return true;

        t_bInDialog               = true;
        const AssertAction action = pfnDialog( pExpression, pMessage, location );
        t_bInDialog               = false;
        switch ( action )
        {
            case AssertAction::Break:
            {
                return true;
            }
            case AssertAction::IgnoreOnce:
            {
                return false;
            }
            case AssertAction::IgnoreAlways:
            {
                if ( isIgnoredAssertSiteRemembered() == false )
                    return false; // 설정이 "기억하지 않음" 이면 이번만 넘긴다 — 다음에 같은 자리에서 다시 묻는다
                const size_t fileLength = std::strlen( location.file_name() );
                if ( location.line() == 0 || fileLength >= constant::file::kMaxPathSize )
                    return false; // 모르는 자리와 칸에 담지 못하는 자리는 기억하지 않는다(다음에 다시 묻는다)
                IgnoredAssertSite& site = state._arrIgnoredSite[state._ignoredSiteCount % AssertDialogState::kMaxIgnoredSiteCount];
                std::memcpy( site._arrFile, location.file_name(), fileLength + 1 );
                site._line = location.line();
                ++state._ignoredSiteCount;
                return false;
            }
        }
        return true;
    }

    bool AssertUtil::reportIndexOutOfRange( const utf8* pExpression, size_t index, size_t size, const source_location location ) noexcept
    {
        utf8 arrMessage[kLowLevelMessageCapacity];
        LowLevelReportUtil::formatLowLevelMessage( arrMessage, kLowLevelMessageCapacity, "index %zu out of range (size %zu)", index, size );
        // `printAssertFailure` 와 같은 꼴로 stderr 에만 동기로 남긴다 — 멈추기 전에 글이 남아야 하고, 로그로 보내지 않는 것도 `SW_ASSERT` 와 같다.
        LowLevelReportUtil::writeStandardError( "\n[SW_CHECK_INDEX] %s: %s\n  at %s:%u\n", pExpression, arrMessage, location.file_name(), location.line() );
        return tryCaptureAssert() == false && shouldBreakOnAssert( pExpression, arrMessage, location );
    }
#endif
} // namespace sw::internal
