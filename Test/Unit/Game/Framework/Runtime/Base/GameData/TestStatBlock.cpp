// StatBlockTest — 속성 읽기(`XMLFields`)는 모든 속성이 유한한 숫자여야 한다.
#define SW_TEST_INTERNAL // 읽기 검증에 엔진의 타입 표를 넘긴다
#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestStatBlock )

using namespace sw;

/** @brief [StatBlockTest] 적힌 숫자 속성을 모두 능력치로 더한다 */
SW_TEST_CASE( StatBlockTest, ReadAttributesAddsEveryAttribute )
{
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Cost gold="10" wood="-2.5"/>)" ) );
    ValidationContext context( "test" );
    const auto [stats, bRead] = XMLFields::readProperties<StatBlock>( document.getRoot( "Cost" ), context );
    SW_EXPECT_TRUE( bRead );
    SW_EXPECT_FALSE( context.hasError() );
    SW_EXPECT_EQUAL( size_t( 2 ), stats.getCount() );
    SW_EXPECT_EQUAL( 10.0f, stats.getValue( hashed_string( "gold" ) ) );
    SW_EXPECT_EQUAL( -2.5f, stats.getValue( hashed_string( "wood" ) ) );
}

/** @brief [StatBlockTest] 숫자가 아니거나 유한하지 않은 속성은 오류이고 더하지 않는다. 오타(`1O`)가 비용 0 으로 바뀌지 않는다 */
SW_TEST_CASE( StatBlockTest, ReadAttributesRejectsNonNumbers )
{
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Cost gold="1O" wood="inf" stone="3"/>)" ) );
    ValidationContext context( "test" );
    const auto [stats, bRead] = XMLFields::readProperties<StatBlock>( document.getRoot( "Cost" ), context );
    SW_EXPECT_FALSE( bRead );
    SW_EXPECT_EQUAL( 2u, ValidationContextTestAccess::countWithLogID( context, "XMLFields.ValueUnreadable" ) );
    (void)context.report();
    SW_EXPECT_EQUAL( size_t( 1 ), stats.getCount() );
    SW_EXPECT_FALSE( stats.hasValue( hashed_string( "gold" ) ) );
}

/** @brief [StatBlockTest] 읽는 쪽이 모르는 이름은 이름마다 오류다. 조회는 0 을 돌려주어 오타를 알리지 못한다 */
SW_TEST_CASE( StatBlockTest, NamesNothingReadsAreErrors )
{
    static constexpr const utf8* kArrKnown[] = { "gold", "wood" };
    StatBlock                    stats;
    stats.setValue( hashed_string( "wood" ), 1.0f );
    ValidationContext context( "test" );
    SW_EXPECT_TRUE( stats.validateNames( kArrKnown, "house", context ) );
    SW_EXPECT_FALSE( context.hasError() );

    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    stats.setValue( hashed_string( "godl" ), 1.0f );
    stats.setValue( hashed_string( "stone" ), 1.0f );
    SW_EXPECT_FALSE( stats.validateNames( kArrKnown, "house", context ) );
    SW_EXPECT_EQUAL( 2u, ValidationContextTestAccess::countWithLogID( context, "StatBlock.UnknownName" ) );
    (void)context.report();
}

/**
 * @brief [StatBlockTest] 읽은 블록(세이브 · 데이터)의 이름이 겹치면 읽기 검사가 거절한다 — 비용 { gold:5, gold:5 } 는 금 6 으로 `canAfford` 를 지나 10 을 뺀다
 * @details 공개 API 는 겹침을 만들지 않아 칸을 프로퍼티로 고친다(읽기가 넣는 바이트와 같은 모양).
 */
SW_TEST_CASE( StatBlockTest, RepeatedNameFailsReadCheck )
{
    const TypeInfo* const pType = StatBlock::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const PropertyInfo* const pList = pType->findProperty( hashed_string( "_listValue" ) );
    SW_REQUIRE_NOT_NULL( pList );

    StatBlock cost;
    ExtraAttributeList<StatValue>& listValue = *static_cast<ExtraAttributeList<StatValue>*>( pList->getRawPointer( &cost ) ); // 칸이 비공개라 프로퍼티로 쓴다
    listValue.push_back( StatValue{ hashed_string( "gold" ), 5.0f } );
    SW_EXPECT_FALSE( ReflectionValidation::validateRead( *pType, &cost, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ).hasError() );
    listValue.push_back( StatValue{ hashed_string( "gold" ), 5.0f } );
    SW_EXPECT_TRUE( ReflectionValidation::validateRead( *pType, &cost, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ).hasError() );
}

SW_TEST_FILE_END()
