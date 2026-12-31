/**
 * @file TestFlags.h
 * @brief 테스트 데이터가 읽는 게임 플래그를 플래그 선언 표(`FlagRegistry`)에 선언합니다. 런타임은 팩의 플래그 표(`*.flags.xml`)가 선언한 플래그만 읽는다.
 * @details 테스트 전용 이름은 팩 표에 두지 않고 쓰는 케이스가 데이터를 읽기 전에 선언한다. 선언은 더하기만 하므로 여러 케이스가 같은 이름을 선언해도 된다.
 *          선언되지 않은 이름의 판정(읽기 오류)을 보는 케이스는 어느 케이스도 선언하지 않는 이름을 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"

#include "Framework/TestRunner.h"

#include <initializer_list>

namespace sw::test
{
    /** @brief @p pName 플래그를 수명 @p lifetime · 범위 @p scope 로 선언하고 돌려줍니다(코드가 `FlagName` 칸을 손으로 채우는 케이스). 같은 이름은 케이스마다 같은 수명 · 범위로 선언한다. */
    inline FlagName TestRunner::declareTestFlag( const utf8* pName, FlagLifetime lifetime = FlagLifetime::Permanent, FlagScope scope = FlagScope::World )
    {
        const expected<FlagName::DeclareResult> declared = FlagRegistry::declare( hashed_string( pName ), lifetime, scope );
        SW_ASSERT( declared.has_value() && "a test flag name is empty or collides with another spelling, lifetime or scope" );
        return declared.has_value() ? declared->_name : FlagName{};
    }

    /** @brief @p listName 의 플래그를 수명 @p lifetime 으로 선언합니다. */
    inline void TestRunner::declareTestFlags( std::initializer_list<const utf8*> listName, FlagLifetime lifetime = FlagLifetime::Permanent )
    {
        for ( const utf8* pName : listName )
        {
            (void)TestRunner::declareTestFlag( pName, lifetime );
        }
    }
} // namespace sw::test
