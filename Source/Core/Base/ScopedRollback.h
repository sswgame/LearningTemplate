/**
 * @file ScopedRollback.h
 * @brief 범위를 벗어날 때 되돌리는 범용 도구 둘입니다. 값 하나는 `ScopedRollback`, 되돌리는 문장은 `ScopeExit` 로 적습니다.
 * @details 한 함수에서만 쓰는 "저장하고 바꾼 뒤 되돌림" · "열고 닫음" 짝을 위해 소멸자만 있는 지역 형식을 새로 만들지 않는다(언리얼 `TGuardValue` · `ON_SCOPE_EXIT`).
 *          단계마다 손으로 `value = before` 를 적으면 새 실패 길이 생길 때 복원을 빠뜨린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include <utility>

namespace sw
{
    /**
     * @class ScopedRollback
     * @brief 만든 때의 @p T 값을 쥐고 있다가, `commit` 없이 소멸하면 대상에 되돌려 놓습니다. 대상은 범위보다 오래 살아야 한다.
     * @details 가방처럼 여러 단계로 고치다 중간에 실패할 수 있는 값을 "전부 아니면 없음" 으로 만들거나(`commit`), 범위 동안만 다른 값을 둔다(값을 받는 생성자).
     *          @p T 는 이동 대입이 되어야 하고, 사본을 뜨는 생성자는 복사 생성도 쓴다.
     */
    template <typename T>
    class [[nodiscard]] ScopedRollback final
    {
    public:
        /** @brief 지금 값의 사본을 뜹니다. 바꾸기는 부르는 쪽이 한다. */
        explicit ScopedRollback( T& target )
            : _pTarget{ &target }
            , _before{ target }
        {
        }
        /** @brief 지금 값을 옮겨 두고 @p value 로 바꿉니다. */
        ScopedRollback( T& target, T value )
            : _pTarget{ &target }
            , _before{ std::exchange( target, std::move( value ) ) }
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

    /**
     * @class ScopeExit
     * @brief 범위를 벗어날 때(일찍 return 포함) 받은 람다를 한 번 부릅니다. 여는 문장 바로 다음 줄에 둡니다.
     * @details 지역은 선언 반대 차례로 소멸하므로, 놓는 차례는 이 객체를 둔 자리가 정한다. 람다는 참조로 잡은 지역보다 뒤에 선언한다.
     *          스레드 안전 분석은 람다 몸통을 따로 보므로 `SW_REQUIRES_LOCK` 함수를 부르는 짝에는 쓰지 않는다(능력 주석이 붙은 형식이 맡는다).
     * @code
     *     library.open();
     *     const ScopeExit closeLibrary{ [&library]() { library.close(); } };
     * @endcode
     */
    template <typename TFunction>
    class [[nodiscard]] ScopeExit final
    {
    public:
        explicit ScopeExit( TFunction onExit )
            : _onExit{ std::move( onExit ) }
            , _bActive{ SW_TRUE }
        {
        }
        ~ScopeExit()
        {
            if ( _bActive )
                _onExit();
        }

        ScopeExit( const ScopeExit& )            = delete;
        ScopeExit& operator=( const ScopeExit& ) = delete;

        /** @brief 부르지 않기로 합니다. 이후 소멸은 아무것도 하지 않는다. */
        void release() noexcept { _bActive = SW_FALSE; }

    private:
        TFunction _onExit;
        uint8     _bActive : 1;
    };
} // namespace sw
