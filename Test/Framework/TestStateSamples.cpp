#include "pch.h"

#include "Framework/TestStateSamples.h"

#include "Core/Registry/RegistrationList.h"

namespace sw::test
{
    namespace
    {
        /** @brief 올린 견본입니다(형식 이름이 곧 id). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
        SW_DEFINE_REGISTRY( getStateSampleList, LockedRegistrationList<const StateSample>, RegistrationOrder::Insertion )
    } // namespace

    Subscription StateSample::subscribe( const StateSample* pSample )
    {
        const string_view typeName = pSample != nullptr && pSample->_pTypeName != nullptr ? string_view{ pSample->_pTypeName } : string_view{};
        return getStateSampleList().subscribe( pSample, "Test state sample", typeName );
    }

    const StateSample* StateSample::findStateSample( string_view typeName )
    {
        return getStateSampleList().findByName( typeName );
    }
} // namespace sw::test
