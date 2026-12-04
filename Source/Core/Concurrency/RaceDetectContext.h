/**
 * @file RaceDetectContext.h
 * @brief 컨테이너 래퍼에 붙이는 런타임 데이터 레이스 탐지기입니다(디버그 빌드 전용).
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/ObserverSlot.h"

namespace sw
{
    /**
     * @brief 경합을 찾았을 때 디버거에서 멈추기 전에 부르는 보고 함수입니다(`RaceDetectContext::registerReportFunction`).
     * @details 로그 · 호출 스택은 컨테이너보다 위층이라 여기서 직접 부르지 않고 함수로 받습니다. 보고기는 `DataRaceReporter`(Diagnostics)가 겁니다.
     * @param pMessage    충돌 종류를 적은 문장
     * @param pContext    충돌한 `RaceDetectContext` 의 주소
     * @param readerCount 그 순간 들어와 있던 읽기 수
     * @param writerCount 그 순간 들어와 있던 쓰기 수
     */
    using DataRaceReportSignature = void( const utf8* pMessage, const void* pContext, uint32 readerCount, uint32 writerCount );
    /** @brief 보고 함수 포인터입니다(`DataRaceReportSignature`). */
    using DataRaceReportFunction = DataRaceReportSignature*;
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) RaceDetectContext — 읽기 · 쓰기 수를 센다. 쓰기끼리 겹치거나 읽기와 쓰기가 겹치면 Fatal
    //    컨테이너 멤버(_raceContext)는 Debug 전용이라 Release 에서는 공간을 차지하지 않는다
    // ------------------------------------------------------------------------------
    /**
     * @class RaceDetectContext
     * @brief STL 래퍼 안에 두어 동시 읽기 · 쓰기를 추적합니다. 레이스를 찾으면 보고 함수를 부르고 디버거에서 멈춥니다.
     */
    class SW_API RaceDetectContext
    {
    public:
        /** @brief 카운터를 0 으로 둡니다. */
        constexpr RaceDetectContext() noexcept = default;
        /** @brief 따로 정리할 것이 없습니다. */
        ~RaceDetectContext() = default;

        /** @brief 보고 함수 등록 토큰입니다. 토큰이 사라지면 보고 함수를 뗍니다(그 뒤 경합은 멈추기만 한다). */
        using ReportFunctionSubscription = ObserverSlot<DataRaceReportSignature>::Subscription;
        /** @brief 걸린 보고 함수를 범위 동안 떼어 두는 범위입니다(테스트가 자기 보고 함수를 걸 때). */
        using ReportFunctionSuspension = ObserverSlot<DataRaceReportSignature>::Suspension;

        /**
         * @brief 경합을 찾았을 때 부를 보고 함수를 겁니다. 보고기는 하나라 이미 걸려 있으면 이중 등록 단언이고 빈 토큰입니다.
         *        걸린 것이 없으면 멈추기만 합니다. 모든 구성에 있지만 검사 구성에서만 불립니다.
         */
        [[nodiscard]] static ReportFunctionSubscription registerReportFunction( DataRaceReportFunction pFunction );
        /** @brief 걸린 보고 함수를 범위 동안 떼어 둡니다 — 테스트만 쓴다. */
        [[nodiscard]] static ReportFunctionSuspension suspendReportFunction();
        /** @brief 걸린 보고 함수입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] static DataRaceReportFunction getReportFunction();

#if defined( SW_DO_CHECKS )
        // 복사 · 이동은 허용한다. 컨테이너를 복사해도 컨텍스트는 0 인 초기 상태로 복사된다.
        /** @brief 카운터를 공유하지 않고, 0 으로 초기화된 새 컨텍스트로 복사합니다. */
        constexpr RaceDetectContext( const RaceDetectContext& ) noexcept
            : _state{ 0 } {}
        /** @brief 카운터를 가져오지 않고 0 으로 되돌립니다. */
        RaceDetectContext& operator=( const RaceDetectContext& )
        {
            _state.store( 0 );
            return *this;
        }
        /** @brief 카운터를 가져오지 않고, 0 으로 초기화된 새 컨텍스트로 이동합니다. */
        constexpr RaceDetectContext( RaceDetectContext&& ) noexcept
            : _state{ 0 } {}
        /** @brief 카운터를 가져오지 않고 0 으로 되돌립니다. */
        RaceDetectContext& operator=( RaceDetectContext&& ) noexcept
        {
            _state.store( 0 );
            return *this;
        }

        /** @brief 읽기 수를 올리고, 쓰는 중인 스레드가 있으면 레이스로 보고합니다. */
        void enterRead();
        /** @brief 읽기 수를 내립니다. */
        void exitRead();

        /** @brief 쓰기 수를 올리고, 다른 스레드가 접근 중이면 레이스로 보고합니다. */
        void enterWrite();
        /** @brief 쓰기 수를 내립니다. */
        void exitWrite();
#else
        RaceDetectContext( const RaceDetectContext& )                = default;
        RaceDetectContext& operator=( const RaceDetectContext& )     = default;
        RaceDetectContext( RaceDetectContext&& ) noexcept            = default;
        RaceDetectContext& operator=( RaceDetectContext&& ) noexcept = default;

        // Release 빌드에서는 비용이 없다
        /** @brief Release 에서는 읽기 추적을 하지 않습니다. */
        SW_INLINE void enterRead() {}
        /** @brief Release 에서는 읽기 추적을 하지 않습니다. */
        SW_INLINE void exitRead() {}

        /** @brief Release 에서는 쓰기 추적을 하지 않습니다. */
        SW_INLINE void enterWrite() {}
        /** @brief Release 에서는 쓰기 추적을 하지 않습니다. */
        SW_INLINE void exitWrite() {}
#endif

    private:
#if defined( SW_DO_CHECKS )
        /** @brief 레이스 메시지와 콜 스택을 Fatal 로그로 남깁니다. */
        void triggerDataRace( const utf8* pMessage );

    private:
        // 하위 16비트: 읽기 수(최대 65535)
        // 상위 16비트: 쓰기 수(최대 65535)
        atomic<uint32> _state{ 0 };

        /**
         * @brief 지금 쓰고 있는 스레드의 id 해시입니다. 아무도 없으면 0 입니다.
         *
         * @details 데이터 레이스는 정의상 두 스레드가 있어야 생깁니다. 스레드를 구분하지 않으면 한 스레드가 가드를 잡은 채
         *          같은 객체의 다른 가드 메서드를 부르기만 해도 레이스로 보고합니다. 예를 들어
         *          `sw::set::operator=(initializer_list)` 는 쓰기 가드를 잡고 `clear()` · `insert()` 를 부르는데, 그 둘도 가드를 잡습니다.
         *
         *          `map` 에도 같은 곳이 있고, 쓰기 가드 안에서 const 메서드를 부르는 경우도 모두 같은 모양입니다. 즉 "가드 메서드가
         *          가드 메서드를 부르지 않게 조심한다" 로는 막을 수 없는 구조적인 오탐입니다. 그래서 주인 스레드를 기억해
         *          재진입을 구분합니다.
         *
         * @note 이것은 오탐만 줄입니다. 다른 스레드가 들어오면 id 가 다르므로 그대로 보고됩니다.
         */
        atomic<uint64> _writerThreadID{ 0 };

        /**
         * @brief 읽기가 모두 한 스레드면 그 스레드의 id 해시, 둘 이상이면 `kSharedReaders`, 없으면 0 입니다.
         * @details 쓰기 주인과 칸을 나눈 이유: 칸이 하나면 첫 읽기 스레드가 주인으로 남아, 다른 스레드가 함께 읽는 동안
         *          그 스레드가 쓰기로 들어와도 재진입으로 넘어갑니다.
         */
        atomic<uint64> _readerThreadID{ 0 };
#endif
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) ScopedRaceRead / ScopedRaceWrite — RAII 로 enter/exit
    // ------------------------------------------------------------------------------
    /**
     * @struct ScopedRaceRead
     * @brief 스코프 동안 읽기 접근을 기록합니다.
     */
    struct ScopedRaceRead
    {
#if defined( SW_DO_CHECKS )
        RaceDetectContext& _context;
        /** @brief context 에 읽기 진입을 알립니다. */
        SW_INLINE explicit ScopedRaceRead( RaceDetectContext& context )
            : _context{ context }
        {
            _context.enterRead();
        }

        /** @brief 읽기를 끝냅니다. */
        SW_INLINE ~ScopedRaceRead() { _context.exitRead(); }

        // 복사본이 소멸하며 진입 한 번에 퇴장을 두 번 기록한다 — 가드는 복사하지 않는다.
        ScopedRaceRead( const ScopedRaceRead& )            = delete;
        ScopedRaceRead& operator=( const ScopedRaceRead& ) = delete;
#else
        /** @brief Release 에서는 추적하지 않습니다. */
        SW_INLINE explicit ScopedRaceRead( const RaceDetectContext& ) {}
#endif
    };
} // namespace sw

namespace sw
{
    /**
     * @struct ScopedRaceWrite
     * @brief 스코프 동안 쓰기 접근을 기록합니다.
     */
    struct ScopedRaceWrite
    {
#if defined( SW_DO_CHECKS )
        RaceDetectContext& _context;
        /** @brief context 에 쓰기 진입을 알립니다. */
        SW_INLINE explicit ScopedRaceWrite( RaceDetectContext& context )
            : _context{ context }
        {
            _context.enterWrite();
        }

        /** @brief 쓰기를 끝냅니다. */
        SW_INLINE ~ScopedRaceWrite() { _context.exitWrite(); }

        // 복사본이 소멸하며 진입 한 번에 퇴장을 두 번 기록한다 — 가드는 복사하지 않는다.
        ScopedRaceWrite( const ScopedRaceWrite& )            = delete;
        ScopedRaceWrite& operator=( const ScopedRaceWrite& ) = delete;
#else
        /** @brief Release 에서는 추적하지 않습니다. */
        SW_INLINE explicit ScopedRaceWrite( const RaceDetectContext& ) {}
#endif
    };
} // namespace sw

// ------------------------------------------------------------------------------
// 3) 컨테이너 훅 — Release · C++17 에서 멤버와 가드가 바이너리에 남지 않게 한다
//    [[no_unique_address]] 는 C++20 기능이라 쓰지 않는다
// ------------------------------------------------------------------------------
#if defined( SW_DO_CHECKS )
    #define SW_RACE_CTX_MEMBER mutable ::sw::RaceDetectContext _raceContext{};

    // 가드는 `this->` 로 멤버를 짚는다 — 멤버가 템플릿 기반 형식(`internal::SortedContainerBase` · `internal::DenseHashTable`)에 있어도
    // 파생 템플릿의 멤버 함수에서 찾힌다(템플릿의 2 단계 이름 찾기는 의존 기반 형식의 멤버를 한정 없이는 보지 않는다).
    #define SW_SCOPED_RACE_READ()                                      \
        const ::sw::ScopedRaceRead SW_CONCAT( _swRaceRead_, __LINE__ ) \
        {                                                              \
            this->_raceContext                                         \
        }
    #define SW_SCOPED_RACE_WRITE()                                       \
        const ::sw::ScopedRaceWrite SW_CONCAT( _swRaceWrite_, __LINE__ ) \
        {                                                                \
            this->_raceContext                                           \
        }
    #define SW_SCOPED_RACE_READ_OTHER( otherObj )                           \
        const ::sw::ScopedRaceRead SW_CONCAT( _swRaceReadOther_, __LINE__ ) \
        {                                                                   \
            ( otherObj )._raceContext                                       \
        }
    #define SW_SCOPED_RACE_WRITE_OTHER( otherObj )                            \
        const ::sw::ScopedRaceWrite SW_CONCAT( _swRaceWriteOther_, __LINE__ ) \
        {                                                                     \
            ( otherObj )._raceContext                                         \
        }
#else
    #define SW_RACE_CTX_MEMBER
    #define SW_SCOPED_RACE_READ()
    #define SW_SCOPED_RACE_WRITE()
    #define SW_SCOPED_RACE_READ_OTHER( otherObj )
    #define SW_SCOPED_RACE_WRITE_OTHER( otherObj )
#endif
