// CustomizationValueSetTest — 읽은 꾸미기 값 집합(세이브 · 데이터)은 이름마다 값 하나다.
#define SW_TEST_INTERNAL // 읽기 검증에 엔진의 타입 표를 넘긴다
#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Game/Framework/Runtime/Base/GameData/CustomizationValueSet.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCustomizationValueSet )

using namespace sw;

namespace
{
    struct CustomizationValueSetTestInternal
    {
        /** @brief 비공개 칸 `_listValue` 입니다. 공개 API 는 겹침 · 빈 이름을 만들지 않아 읽기가 넣는 모양을 프로퍼티로 만든다. */
        static vector<CustomizationValue>& getList( const PropertyInfo& list, CustomizationValueSet& set ) { return *static_cast<vector<CustomizationValue>*>( list.getRawPointer( &set ) ); }

        static CustomizationValue makeValue( const utf8* pParameter, float32 number )
        {
            CustomizationValue value;
            value._parameter = hashed_string( pParameter );
            value._number    = float4( number, 0.0f, 0.0f, 0.0f );
            return value;
        }
    };
} // namespace

/**
 * @brief [CustomizationValueSetTest] 겹친 이름 · 빈 이름은 읽기 검사가 거절한다 — 겹치면 `setValue` 가 첫 값만 고치고 `isEquivalent` 가 방향마다 다른 답을 낸다
 */
SW_TEST_CASE( CustomizationValueSetTest, RepeatedOrEmptyParameterFailsReadCheck )
{
    using Internal              = CustomizationValueSetTestInternal;
    const TypeInfo* const pType = CustomizationValueSet::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const PropertyInfo* const pList = pType->findProperty( hashed_string( "_listValue" ) );
    SW_REQUIRE_NOT_NULL( pList );

    CustomizationValueSet repeated;
    Internal::getList( *pList, repeated ).push_back( Internal::makeValue( "height", 1.0f ) );
    SW_EXPECT_FALSE( ReflectionValidation::validateRead( *pType, &repeated, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ).hasError() );
    Internal::getList( *pList, repeated ).push_back( Internal::makeValue( "height", 2.0f ) );
    SW_EXPECT_TRUE( ReflectionValidation::validateRead( *pType, &repeated, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ).hasError() );

    CustomizationValueSet unnamed;
    Internal::getList( *pList, unnamed ).push_back( Internal::makeValue( "", 1.0f ) );
    SW_EXPECT_TRUE( ReflectionValidation::validateRead( *pType, &unnamed, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ).hasError() );
}

SW_TEST_FILE_END()
