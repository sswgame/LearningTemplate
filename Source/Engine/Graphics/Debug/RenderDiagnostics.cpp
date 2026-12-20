#include "pch.h"

#include "Engine/Graphics/Debug/RenderDiagnostics.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Registry/RegistrationSlot.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"

#include <atomic>
#include <cstring>
#include <type_traits>

namespace sw
{
    namespace
    {
        /** @brief 붙은 채우는 함수입니다(이미지에 하나 — 둘째는 거절). 걸기 · 떼기는 정적 초기화 · 종료 때, 부르기는 게임 스레드(`publish`)만. Engine 이미지의 함수 정적이라 등록한 이미지(개발 도구)보다 오래 산다. */
        SW_DEFINE_REGISTRATION_SLOT( getProviderSlot, void( RenderDiagnosticsPolicy& ), "RenderDiagnosticsProvider" )

        static_assert( std::is_trivially_copyable<RenderDiagnosticsPolicy>::value, "RenderDiagnosticsPolicy must stay trivially copyable for the word copy" );
        static_assert( sizeof( RenderDiagnosticsPolicy ) % sizeof( uint64 ) == 0, "RenderDiagnosticsPolicy must fill whole 8-byte words (pad the tail)" );

        /**
         * @brief 정책의 잠금 없는 게시 사본입니다(seqlock). 쓰는 쪽은 게임 스레드 하나, 읽는 쪽은 아무 스레드(드로우마다 읽는 bindless 검사 포함)입니다.
         * @details 칸이 8 바이트를 넘어 `atomic<RenderDiagnosticsPolicy>` 가 잠금 없이 되지 않아(MSVC 16 바이트) 8 바이트 낱말 배열 + 순번으로 둔다. 순번이 홀수인 동안은 쓰는 중이다.
         *          읽는 쪽은 순번이 같은 채로 낱말을 모두 읽으면 한 시점의 사본이다(Boehm, "Can Seqlocks Get Along With Programming Language Memory Models?").
         */
        class PublishedPolicy
        {
        public:
            /** @brief 기본 정책으로 시작합니다(채우는 쪽이 없으면 읽는 쪽이 이 값을 본다). */
            PublishedPolicy()
                : _sequence{ 0 }
                , _arrWord{}
            {
                store( RenderDiagnosticsPolicy{} );
            }

            void store( const RenderDiagnosticsPolicy& policy )
            {
                uint64 arrWord[kWordCount]{};
                std::memcpy( arrWord, &policy, sizeof( policy ) );
                const uint32 sequence = _sequence.load( std::memory_order_relaxed );
                _sequence.store( sequence + 1, std::memory_order_relaxed );
                std::atomic_thread_fence( std::memory_order_release );
                for ( size_t index = 0; index < kWordCount; ++index )
                {
                    _arrWord[index].store( arrWord[index], std::memory_order_relaxed );
                }
                _sequence.store( sequence + 2, std::memory_order_release );
            }

            [[nodiscard]] RenderDiagnosticsPolicy load() const
            {
                uint64 arrWord[kWordCount]{};
                for ( ;; )
                {
                    const uint32 before = _sequence.load( std::memory_order_acquire );
                    if ( ( before & 1u ) != 0 )
                        continue; // 쓰는 중이다 — 낱말 몇 개를 쓰는 짧은 구간이라 다시 읽는다
                    for ( size_t index = 0; index < kWordCount; ++index )
                    {
                        arrWord[index] = _arrWord[index].load( std::memory_order_relaxed );
                    }
                    std::atomic_thread_fence( std::memory_order_acquire );
                    if ( _sequence.load( std::memory_order_relaxed ) == before )
                        break;
                }
                RenderDiagnosticsPolicy policy{};
                std::memcpy( &policy, arrWord, sizeof( policy ) );
                return policy;
            }

        private:
            static constexpr size_t kWordCount = sizeof( RenderDiagnosticsPolicy ) / sizeof( uint64 );

            atomic<uint32> _sequence;
            atomic<uint64> _arrWord[kWordCount];
        };

        /** @brief 게임 스레드가 내보낸 정책 사본입니다. 다른 스레드(렌더 · 기록 워커 · 셰이더 컴파일)는 이것만 읽는다. 함수 정적이라 정적 초기화 중 등록에서도 선 뒤에 쓴다. */
        PublishedPolicy& getPublishedPolicy()
        {
            static PublishedPolicy s_published;
            return s_published;
        }
    } // namespace

    RenderDiagnosticsPolicy RenderDiagnostics::loadPublished()
    {
        return getPublishedPolicy().load( std::memory_order_acquire );
    }

    void RenderDiagnostics::publish()
    {
        // 엔진 서비스가 묶이기 전(정적 등록 · 명령줄 직후의 기동)은 게임 스레드 하나뿐이라 확인할 주인이 아직 없다.
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<TaskSubsystem>().ensureMainThread();
        RenderDiagnosticsPolicy         policy{};
        const RenderDiagnosticsProvider provider = getProviderSlot().get();
        if ( provider != nullptr )
            provider( policy );
        getPublishedPolicy().store( policy, std::memory_order_release );
    }

    Subscription RenderDiagnostics::subscribeProvider( RenderDiagnosticsProvider provider )
    {
        Subscription binding = getProviderSlot().bind( provider, "Render diagnostics provider" );
        if ( binding.isActive() )
            publish(); // 기동 전 읽기가 채우는 쪽의 값을 보게 한다(명령줄 값은 엔진이 기동에서 다시 내보낸다)
        return binding;
    }
} // namespace sw
