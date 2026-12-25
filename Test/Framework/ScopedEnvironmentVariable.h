/**
 * @file ScopedEnvironmentVariable.h
 * @brief 케이스가 환경 변수를 바꾸고, 스코프를 나갈 때 앞 상태(값 · 없음)로 되돌리는 RAII 가드입니다.
 * @details 손으로 "앞 값 저장 → 바꿈 → 되돌림" 을 쓰면 사이의 `SW_REQUIRE_*` 가 케이스를 끊을 때 되돌림이 건너뛰어져, 같은 프로세스의 뒤 케이스가 바뀐 환경을 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Process/Process.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    /**
     * @class ScopedEnvironmentVariable
     * @brief 환경 변수 하나의 지금 상태를 기억했다가 사라질 때 되돌립니다. 그 사이의 바꾸기 · 지우기는 케이스가 자유로 한다.
     */
    class ScopedEnvironmentVariable final
    {
    public:
        /** @brief 지금 상태만 기억합니다. */
        explicit ScopedEnvironmentVariable( string_view name )
            : _name{ name }
            , _previous{}
            , _bHadValue{ SW_FALSE }
        {
            _bHadValue = Process::tryReadEnvironment( _name, _previous ) ? SW_TRUE : SW_FALSE;
        }
        /** @brief 지금 상태를 기억하고 @p value 로 바꿉니다. */
        ScopedEnvironmentVariable( string_view name, string_view value )
            : ScopedEnvironmentVariable( name )
        {
            SW_EXPECT_TRUE( Process::trySetEnvironment( _name, value ) );
        }
        ~ScopedEnvironmentVariable()
        {
            if ( _bHadValue )
                SW_EXPECT_TRUE( Process::trySetEnvironment( _name, _previous ) );
            else
                SW_EXPECT_TRUE( Process::tryUnsetEnvironment( _name ) );
        }

        ScopedEnvironmentVariable( const ScopedEnvironmentVariable& )            = delete;
        ScopedEnvironmentVariable& operator=( const ScopedEnvironmentVariable& ) = delete;

    private:
        string _name;
        string _previous; ///< 만들 때의 값. 없었으면 빈 글이다
        uint8  _bHadValue : 1;
    };
} // namespace sw::test
