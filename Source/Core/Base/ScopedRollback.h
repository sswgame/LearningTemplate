/**
 * @file ScopedRollback.h
 * @brief 값 하나를 범위 앞의 사본으로 되돌리는 범위 `ScopedRollback` 입니다.
 * @details 가방처럼 여러 단계로 고치다 중간에 실패할 수 있는 값을 "전부 아니면 없음" 으로 만든다. 만들 때 사본을 뜨고, `commit` 을 부르지 않고 범위를 나가면(일찍 return 포함) 되돌린다.
 *          단계마다 손으로 `value = before` 를 적으면 새 실패 길이 생길 때 복원을 빠뜨린다. 언리얼 · 유니티에는 값 전체의 트랜잭션 범위가 없고(언리얼 `FScopedTransaction` 은 에디터 되돌리기 전용이다), 같은 일을 `ScopeGuard` 꼴로 쓴다.
 */
#pragma once
#include <utility>

namespace sw
{
    /**
     * @class ScopedRollback
     * @brief 만든 때의 @p T 사본을 쥐고 있다가, `commit` 없이 소멸하면 대상에 되돌려 놓습니다. 대상은 범위보다 오래 살아야 한다.
     * @details @p T 는 복사 생성과 이동 대입이 되어야 한다. 사본은 만들 때 한 번 뜨고 되돌릴 때는 옮긴다.
     */
    template <typename T>
    class [[nodiscard]] ScopedRollback final
    {
    public:
        explicit ScopedRollback( T& target )
            : _pTarget{ &target }
            , _before{ target }
        {
        }
        ~ScopedRollback()
        {
            if ( _pTarget != nullptr )
                *_pTarget = std::move( _before );
        }

        ScopedRollback( const ScopedRollback& )            = delete;
        ScopedRollback& operator=( const ScopedRollback& ) = delete;

        /** @brief 지금 값을 받아들입니다. 이후 소멸은 되돌리지 않는다. */
        void commit() noexcept { _pTarget = nullptr; }

    private:
        T* _pTarget;
        T  _before;
    };
} // namespace sw
