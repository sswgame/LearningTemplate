#include "pch.h"

#include "Framework/TestStateSamples.h"

#include "Core/Registry/RegistrationList.h"

namespace sw::test
{
    namespace
    {
        struct TestStateSamplesInternal
        {
            /** @brief 올린 견본입니다(형식 이름이 곧 id). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_LOCKED_REGISTRATION_LIST( getList, const StateSample, "TestStateSample", RegistrationOrder::Insertion, true )
        };
    } // namespace

    bool registerStateSample( const StateSample* pSample )
    {
        const string_view typeName = pSample != nullptr && pSample->_pTypeName != nullptr ? string_view{ pSample->_pTypeName } : string_view{};
        return TestStateSamplesInternal::getList().addLogged( pSample, "Test state sample", typeName ) == RegistrationResult::Added;
    }

    void unregisterStateSample( const StateSample* pSample )
    {
        (void)TestStateSamplesInternal::getList().remove( pSample );
    }

    const StateSample* findStateSample( string_view typeName )
    {
        return TestStateSamplesInternal::getList().findByName( typeName );
    }
} // namespace sw::test
