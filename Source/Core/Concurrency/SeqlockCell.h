/**
 * @file SeqlockCell.h
 * @brief 값 하나를 잠금 없이 읽는 seqlock 칸입니다. 쓰는 스레드 모델(`SeqlockWriters`)을 템플릿 인자로 고릅니다.
 * @details 리눅스 커널 `seqcount_t` · `seqlock_t` 자리다. 언리얼 · 유니티 · Godot 은 공개 seqlock 형식 없이 쓰는 곳마다 짜므로 여기 한 벌을 두고
 *          진단 링(`RingBuffer`) · 행 스냅샷 · 리플렉션 캐시가 함께 쓴다.
 *          seqlock 의 규약은 쓰기가 하나일 때만 성립한다. `Single` 은 그 약속을 검사 구성에서 확인하고, `Multiple` 은 쓰기끼리 잠금으로 한 줄로 세운다.
 *          값은 64 비트 원자 낱말로 나눠 relaxed 로 담는다. 덮이는 중에 읽어도 데이터 레이스가 아니고, 읽는 쪽은 앞뒤 순번이 같을 때만 값을 받는다.
 *          순번은 0 이면 쓴 적 없음, `kWriting` 이면 쓰는 중, 그 밖이면 마지막으로 끝난 쓰기의 번호다.
 *          읽기는 잠그지 않고 기다리지 않는다. 쓰는 쪽이 도중에 멈춘 채 크래시 처리기 · 행 감시가 읽어도 실패로 돌아올 뿐이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/thread.h"

namespace sw
{
    /** @brief seqlock 에 쓰는 스레드 모델입니다. */
    enum class SeqlockWriters : uint8
    {
        Single,   ///< 쓰는 스레드 하나. 검사 구성은 첫 쓰기 스레드를 기억하고 다른 스레드의 쓰기를 단언한다
        Multiple, ///< 어느 스레드에서나 쓴다. 쓰기끼리 잠금으로 한 줄로 세운다(리눅스 `seqlock_t` 의 쓰기 잠금)
    };

    /**
     * @brief 단일 쓰기 약속의 검사입니다. `Multiple` 과 검사를 끈 구성에서는 빈 형식이라 빈 기반으로 둔 칸의 크기가 늘지 않습니다.
     * @details 리눅스 `seqcount_LOCKNAME_t` 가 lockdep 로 쓰기 직렬화를 확인하는 자리다.
     */
    template <SeqlockWriters TWriters>
    class SeqlockWriterCheck
    {
    protected:
        void assertWriterThread() {}
    };

#if defined( SW_DO_CHECKS )
    template <>
    class SeqlockWriterCheck<SeqlockWriters::Single>
    {
    protected:
        /** @brief 첫 쓰기 스레드를 기억하고, 다른 스레드가 쓰면 단언합니다. */
        void assertWriterThread()
        {
            const std::thread::id current = std::this_thread::get_id();
            std::thread::id       writer  = _writerThread.load( std::memory_order_relaxed );
            if ( writer == current )
                return;
            if ( writer == std::thread::id{} && _writerThread.compare_exchange_strong( writer, current, std::memory_order_relaxed, std::memory_order_relaxed ) )
                return;
            SW_LOW_LEVEL_ASSERT( writer == current, "SeqlockCell: a single-writer cell was written from a second thread - use SeqlockWriters::Multiple" );
        }

    private:
        atomic<std::thread::id> _writerThread{};
    };
#endif

    /**
     * @class SeqlockCell
     * @brief 값 하나의 seqlock 칸입니다.
     * @details `Single` 은 `write` 로 쓴다. `Multiple` 은 순번을 쓰기 잠금으로 겸해 `tryWriteWithoutWaiting` 이 CAS 로 잡은 쓰기만 쓰고,
     *          칸 여럿을 잠금 하나로 묶는 쪽(링)은 자기 잠금을 쥔 채 `writeSerialized` 를 부른다.
     *          번호를 받는 쓰기는 링처럼 칸 하나를 여러 바퀴가 나눠 쓸 때 읽는 쪽이 그 바퀴의 값만 받게 한다(`tryRead( value, sequence )`).
     * @tparam T        값 형식(복사가 바이트 복사인 형식)
     * @tparam TWriters 쓰는 스레드 모델
     */
    template <typename T, SeqlockWriters TWriters>
    class SeqlockCell : private SeqlockWriterCheck<TWriters>
    {
        static_assert( std::is_trivially_copyable<T>::value, "a SeqlockCell copies values as raw words" );

        static constexpr uint32 kWordCount = static_cast<uint32>( ( sizeof( T ) + sizeof( uint64 ) - 1 ) / sizeof( uint64 ) );

    public:
        static constexpr uint64 kWriting        = ~0ull; ///< 쓰는 중인 칸의 순번
        static constexpr uint32 kReadAttempts   = 64;    ///< `readRetrying` 이 읽어 보는 횟수(쓰기 하나는 낱말 몇 개를 담는 동안이라 넉넉하다)
        static constexpr uint32 kWriteSpinCount = 64;    ///< `writeRetrying` · `readWaiting` 이 `cpuPause` 로 도는 횟수. 넘으면 차례를 내준다

        /** @brief 쓴 적 없는 칸입니다(`tryRead` 는 false). */
        SeqlockCell() = default;
        /**
         * @brief 처음부터 @p initial 이 읽히는 칸입니다(순번 1). 읽는 쪽이 "쓴 적 없음" 을 만나지 않는 칸(`readWaiting`)의 시작값입니다.
         * @details 쓰기 스레드 검사를 거치지 않는다 — 함수 정적처럼 처음 부른 스레드가 정해지지 않는 곳에서 만들어도 그 스레드가 쓰는 쪽으로 박히지 않는다.
         */
        explicit SeqlockCell( const T& initial ) { writeWords( initial, 1 ); }

        /** @brief (단일 쓰기) 앞 순번 + 1 을 번호로 @p value 를 씁니다. */
        void write( const T& value )
        {
            static_assert( TWriters == SeqlockWriters::Single, "a multiple-writer cell writes through tryWriteWithoutWaiting or writeSerialized" );
            this->assertWriterThread();
            writeWords( value, _sequence.load( std::memory_order_relaxed ) + 1 );
        }
        /** @brief (단일 쓰기) @p sequence(0 과 `kWriting` 이 아닌 번호)로 @p value 를 씁니다. */
        void write( const T& value, uint64 sequence )
        {
            static_assert( TWriters == SeqlockWriters::Single, "a multiple-writer cell writes through tryWriteWithoutWaiting or writeSerialized" );
            SW_ASSERT( sequence != 0 && sequence != kWriting );
            this->assertWriterThread();
            writeWords( value, sequence );
        }

        /**
         * @brief (여러 쓰기) 다른 쓰기를 기다리지 않고 앞 순번 + 1 을 번호로 씁니다. 다른 스레드가 쓰는 중이면 쓰지 않고 false 입니다.
         * @details 순번을 `kWriting` 으로 바꾸는 CAS 가 쓰기 잠금이다. 성공을 acquire 로 해야 앞 쓰기의 낱말 저장이 이 쓰기의 낱말 저장보다 먼저 일어난다(같은 낱말의 수정 순서).
         */
        [[nodiscard]] bool tryWriteWithoutWaiting( const T& value )
        {
            static_assert( TWriters == SeqlockWriters::Multiple, "a single-writer cell has no other writers to wait for" );
            uint64 previous = _sequence.load( std::memory_order_relaxed );
            if ( previous == kWriting || _sequence.compare_exchange_strong( previous, kWriting, std::memory_order_acquire, std::memory_order_relaxed ) == false )
                return false;
            writeWords( value, previous + 1 );
            return true;
        }
        /**
         * @brief (여러 쓰기) 다른 쓰기가 칸을 쥐었으면 놓을 때까지 다시 잡고 씁니다. 마지막에 부른 쓰기의 값이 남아야 하는 칸(프레임마다 올리는 통계 한 벌)이 쓴다.
         * @details 버려도 되는 쓰기(캐시)는 `tryWriteWithoutWaiting` 을 쓴다. 쓰기가 쥐는 동안은 낱말 몇 개를 담는 동안뿐이라 기다림이 짧다.
         */
        void writeRetrying( const T& value )
        {
            uint32 spinCount = 0;
            while ( tryWriteWithoutWaiting( value ) == false )
            {
                pauseOrYield( spinCount );
            }
        }
        /** @brief (여러 쓰기) 부르는 쪽이 쥔 잠금(링의 `_writerLock`)이 쓰기를 한 줄로 세운 채 @p sequence 로 씁니다. */
        void writeSerialized( const T& value, uint64 sequence )
        {
            static_assert( TWriters == SeqlockWriters::Multiple, "a single-writer cell writes through write" );
            SW_ASSERT( sequence != 0 && sequence != kWriting );
            writeWords( value, sequence );
        }

        /** @brief 마지막으로 끝난 쓰기의 값을 읽습니다. 쓴 적이 없거나 쓰기와 겹쳤으면 false 이고 @p outValue 는 그대로입니다. */
        [[nodiscard]] bool tryRead( T& outValue ) const { return tryReadWords<false>( outValue, 0 ); }
        /** @brief 순번이 @p sequence 인 값만 읽습니다. 다른 번호이거나 쓰기와 겹쳤으면 false 입니다. */
        [[nodiscard]] bool tryRead( T& outValue, uint64 sequence ) const { return tryReadWords<true>( outValue, sequence ); }
        /**
         * @brief 쓰기와 겹쳐 실패하면 `kReadAttempts` 번까지 다시 읽습니다. 끝내 못 읽었으면(쓴 적 없음 · 쓰는 쪽이 쓰는 도중에 멈춤) false 이고 @p outValue 는 그대로입니다.
         * @details 횟수에 끝이 있어 쓰는 스레드가 멈춘 채 행 감시 · 크래시 처리기가 불러도 돌아온다.
         */
        [[nodiscard]] bool readRetrying( T& outValue ) const
        {
            for ( uint32 attempt = 0; attempt < kReadAttempts; ++attempt )
            {
                if ( tryRead( outValue ) )
                    return true;
            }
            return false;
        }

        /**
         * @brief 쓰기와 겹치면 값을 받을 때까지 기다려 읽습니다(쓰기는 낱말 몇 개를 담는 동안뿐이라 기다림이 짧다). 쓰기가 선점돼도 기본값을 받지 않는다.
         * @details 처음부터 값이 있는 칸(`SeqlockCell( initial )`)만 부른다 — 쓴 적 없는 칸에서는 끝나지 않아 검사 구성이 단언한다. 쓰는 스레드가 멈춘 채 읽을 수 있는
         *          행 감시 · 크래시 처리기는 횟수에 끝이 있는 `readRetrying` 을 쓴다.
         */
        void readWaiting( T& outValue ) const
        {
            SW_ASSERT( _sequence.load( std::memory_order_relaxed ) != 0 );
            uint32 spinCount = 0;
            while ( tryRead( outValue ) == false )
            {
                pauseOrYield( spinCount );
            }
        }

        /** @brief 쓴 적 없는 칸으로 되돌립니다(다음 읽기는 false). 쓰기와 겹치면 그 쓰기가 남을 수 있습니다. */
        void reset() { _sequence.store( 0, std::memory_order_release ); }

    private:
        /** @brief 기다리는 고리의 한 걸음입니다. 쥔 쪽이 선점돼 오래 쥐면 빈 고리가 그 코어를 빼앗으므로, 잠깐 쉬며 돌다가 그 뒤로는 차례를 내준다. */
        static void pauseOrYield( uint32& inoutSpinCount )
        {
            if ( inoutSpinCount < kWriteSpinCount )
            {
                sw::cpuPause();
                ++inoutSpinCount;
            }
            else
            {
                ThreadUtil::yield();
            }
        }

        /** @brief 쓰기가 하나뿐일 때의 seqlock 쓰기입니다. */
        void writeWords( const T& value, uint64 sequence )
        {
            uint64 arrWord[kWordCount]{};
            std::memcpy( arrWord, &value, sizeof( T ) );
            _sequence.store( kWriting, std::memory_order_relaxed );
            std::atomic_thread_fence( std::memory_order_release );
            for ( uint32 wordIndex = 0; wordIndex < kWordCount; ++wordIndex )
            {
                _arrWord[wordIndex].store( arrWord[wordIndex], std::memory_order_relaxed );
            }
            _sequence.store( sequence, std::memory_order_release );
        }

        template <bool TGivenSequence>
        bool tryReadWords( T& outValue, uint64 expectedSequence ) const
        {
            const uint64 before = _sequence.load( std::memory_order_acquire );
            if ( TGivenSequence ? before != expectedSequence : ( before == 0 || before == kWriting ) )
                return false;
            uint64 arrWord[kWordCount];
            for ( uint32 wordIndex = 0; wordIndex < kWordCount; ++wordIndex )
            {
                arrWord[wordIndex] = _arrWord[wordIndex].load( std::memory_order_relaxed );
            }
            std::atomic_thread_fence( std::memory_order_acquire );
            if ( _sequence.load( std::memory_order_relaxed ) != before )
                return false;
            std::memcpy( &outValue, arrWord, sizeof( T ) );
            return true;
        }

    private:
        atomic<uint64> _sequence{ 0 };
        atomic<uint64> _arrWord[kWordCount]{};
    };
} // namespace sw
