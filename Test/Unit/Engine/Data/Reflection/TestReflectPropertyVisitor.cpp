#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Reflection/ScopedTestModule.h"

SW_TEST_FILE_BEGIN( TestReflectPropertyVisitor )

// ReflectVisitTest — 리플렉션 칸을 도는 한 곳(`ReflectPropertyVisitor`). 순서(기반부터) · 구조체 값과 시퀀스 원소로 내려가기 · 멈춤 · 모든 깊이의 잎 바꾸기.

/**
 * @brief [ReflectVisitTest] 기반 칸이 먼저이고, 구조체 칸 다음에 그 안쪽 칸, 구조체 시퀀스면 원소마다 안쪽 칸이 깊이 하나 아래로 온다
 */
SW_TEST_CASE( ReflectVisitTest, VisitsBaseFirstAndNestedValues )
{
    sw::ValidatedChildSubject subject;
    subject._listPart.resize( 2 );
    subject._listPart[1]._weight = 3.0f;

    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo*     pType    = registry.findType( sw::hashed_string( "sw::ValidatedChildSubject" ) );
    SW_REQUIRE_TRUE( pType != nullptr );

    sw::ReflectVisitParams params;
    params._bIntoValues = SW_TRUE;
    sw::vector<sw::string>           listVisited;
    sw::vector<uint32>               listDepth;
    float32                          lastWeight = 0.0f;
    const sw::ReflectPropertyVisitor visitor{ registry, params };
    const bool                       bFinished = visitor.visitProperties( *pType, static_cast<const void*>( &subject ), [&]( const sw::ReflectVisitConstField& field )
                          {
        listVisited.push_back( field._property._name.c_str() );
        listDepth.push_back( field._depth );
        if ( field._depth == 1 && field._property._name == sw::hashed_string( "_weight" ) )
            lastWeight = *static_cast<const float32*>( field._pValue );
        return sw::ReflectVisitFlow::Continue;
    } );

    SW_EXPECT_TRUE( bFinished );
    // _name, _min, _max, _part, (_weight), _listPart, (_weight), (_weight), _extra
    const sw::vector<sw::string> listExpected{ "_name", "_min", "_max", "_part", "_weight", "_listPart", "_weight", "_weight", "_extra" };
    const sw::vector<uint32>     listExpectedDepth{ 0, 0, 0, 0, 1, 0, 1, 1, 0 };
    SW_EXPECT_TRUE( listVisited == listExpected );
    SW_EXPECT_TRUE( listDepth == listExpectedDepth );
    SW_EXPECT_EQUAL( lastWeight, 3.0f );
}

/**
 * @brief [ReflectVisitTest] Stop 이면 그 자리에서 걷기가 끝나고 false 이고, SkipChildren 이면 그 칸 안으로 내려가지 않는다
 */
SW_TEST_CASE( ReflectVisitTest, StopEndsTheWalk )
{
    sw::ValidatedChildSubject subject;
    subject._listPart.resize( 3 );
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo*     pType    = registry.findType( sw::hashed_string( "sw::ValidatedChildSubject" ) );
    SW_REQUIRE_TRUE( pType != nullptr );

    sw::ReflectVisitParams params;
    params._bIntoValues                         = SW_TRUE;
    uint32                           visitCount = 0;
    const sw::ReflectPropertyVisitor visitor{ registry, params };
    const bool                       bFinished = visitor.visitProperties( *pType, static_cast<void*>( &subject ), [&visitCount]( const sw::ReflectVisitField& field )
                          {
        ++visitCount;
        return field._property._name == sw::hashed_string( "_max" ) ? sw::ReflectVisitFlow::Stop : sw::ReflectVisitFlow::Continue;
    } );
    SW_EXPECT_FALSE( bFinished );
    SW_EXPECT_EQUAL( visitCount, 3u ); // _name, _min, _max

    uint32 nestedCount = 0;
    SW_EXPECT_TRUE( visitor.visitProperties( *pType, static_cast<void*>( &subject ), [&nestedCount]( const sw::ReflectVisitField& field )
    {
        if ( field._depth > 0 )
            ++nestedCount;
        return sw::ReflectVisitFlow::SkipChildren;
    } ) );
    SW_EXPECT_EQUAL( nestedCount, 0u );
}

/**
 * @brief [ReflectVisitTest] 방문자가 `onObjectEnd` 를 가지면 객체마다 그 칸(과 안쪽)을 다 돈 뒤 부른다. 안쪽 객체가 먼저이고 최상위가 마지막이다
 */
SW_TEST_CASE( ReflectVisitTest, ObjectEndHookFollowsEachObject )
{
    struct ObjectEndRecorder
    {
        sw::vector<uint32> _listEndDepth;

        sw::ReflectVisitFlow operator()( const sw::ReflectVisitConstField& ) { return sw::ReflectVisitFlow::Continue; }
        void                 onObjectEnd( const sw::TypeInfo&, const void*, const uint32 depth ) { _listEndDepth.push_back( depth ); }
    };

    sw::ValidatedChildSubject subject;
    subject._listPart.resize( 2 );
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo*     pType    = registry.findType( sw::hashed_string( "sw::ValidatedChildSubject" ) );
    SW_REQUIRE_TRUE( pType != nullptr );

    sw::ReflectVisitParams params;
    params._bIntoValues = SW_TRUE;
    ObjectEndRecorder                recorder;
    const sw::ReflectPropertyVisitor visitor{ registry, params };
    SW_EXPECT_TRUE( visitor.visitProperties( *pType, static_cast<const void*>( &subject ), recorder ) );
    // _part, _listPart[0], _listPart[1], 그리고 최상위
    const sw::vector<uint32> listExpected{ 1, 1, 1, 0 };
    SW_EXPECT_TRUE( recorder._listEndDepth == listExpected );
}

/**
 * @brief [ReflectVisitTest] 객체 주소가 nullptr 이면 스키마만 걷고(값 주소 없음, 내려가지 않음), `_bWithBase` 를 끄면 최상위 타입이 선언한 칸만 온다
 */
SW_TEST_CASE( ReflectVisitTest, SchemaWalkAndDeclaredPropertiesOnly )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo*     pType    = registry.findType( sw::hashed_string( "sw::ValidatedChildSubject" ) );
    SW_REQUIRE_TRUE( pType != nullptr );

    sw::ReflectVisitParams params;
    params._bIntoValues = SW_TRUE;
    params._bWithBase   = SW_FALSE;
    sw::vector<sw::string>           listVisited;
    bool                             bAnyValue = false;
    const sw::ReflectPropertyVisitor visitor{ registry, params };
    SW_EXPECT_TRUE( visitor.visitProperties( *pType, static_cast<const void*>( nullptr ), [&]( const sw::ReflectVisitConstField& field )
    {
        listVisited.push_back( field._property._name.c_str() );
        bAnyValue = bAnyValue || field._pValue != nullptr;
        return sw::ReflectVisitFlow::Continue;
    } ) );
    SW_EXPECT_TRUE( listVisited == sw::vector<sw::string>{ "_extra" } );
    SW_EXPECT_FALSE( bAnyValue );
}

/**
 * @brief [ReflectVisitTest] 잎 바꾸기(`ReflectLeafRemapVisitor`)가 모든 깊이에 닿는다 — 구조체 칸 · 구조체 원소 · 맵 값 구조체, 중첩 시퀀스 · 맵의 맵, set 원소 · 맵 키(빼고 다시 넣기),
 *        맵 값 안의 set. 거른 칸은 그 아래까지 그대로다
 */
SW_TEST_CASE( ReflectVisitTest, LeafRemapReachesEveryDepth )
{
    sw::NestedContainerSubject nested;
    nested._grid = {
        { 1, 2 },
        { 3 }
    };
    nested._mapNested["a"]["b"] = 4;
    nested._listInner.resize( 2 );
    nested._listInner[1]._x  = 5;
    nested._mapInner["k"]._x = 6;
    nested._inner._x         = 7;
    sw::ContainerShapeSubject shapes;
    shapes._uniqueID.insert( 8 );
    shapes._mapIDToName[9] = "nine";
    shapes._mapGroupToID["g"].insert( 10 );
    shapes._after = 11;

    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    auto                    filter   = []( const sw::TypeInfo&, const sw::PropertyInfo& prop )
    { return ( prop._name == sw::hashed_string( "_inner" ) ) == false; };
    auto remap = []( const int32& value, const sw::PropertyInfo& )
    { return value + 100; };
    sw::ReflectLeafRemapVisitor<int32, decltype( filter ), decltype( remap )> remapVisitor( registry, sw::hashed_string( "int32" ), filter, remap );
    const sw::ReflectPropertyVisitor                                          propertyVisitor{ registry, decltype( remapVisitor )::makeVisitParams() };
    SW_EXPECT_TRUE( propertyVisitor.visitProperties( *sw::NestedContainerSubject::StaticType(), static_cast<void*>( &nested ), remapVisitor ) );
    SW_EXPECT_TRUE( propertyVisitor.visitProperties( *sw::ContainerShapeSubject::StaticType(), static_cast<void*>( &shapes ), remapVisitor ) );
    SW_EXPECT_FALSE( remapVisitor.takeRemapFailed() );

    SW_EXPECT_TRUE( nested._grid == ( sw::vector<sw::vector<int32>>{
                                        { 101, 102 },
                                        { 103 }
    } ) );
    SW_EXPECT_EQUAL( nested._mapNested["a"]["b"], 104 );
    SW_EXPECT_EQUAL( nested._listInner[0]._x, 100 );
    SW_EXPECT_EQUAL( nested._listInner[1]._x, 105 );
    SW_EXPECT_EQUAL( nested._mapInner["k"]._x, 106 );
    SW_EXPECT_EQUAL( nested._inner._x, 7 ); // 거른 칸
    SW_EXPECT_TRUE( shapes._uniqueID.size() == 1 && sw::ContainerUtil::contains( shapes._uniqueID, 108 ) );
    SW_EXPECT_TRUE( shapes._mapIDToName.size() == 1 && sw::ContainerUtil::contains( shapes._mapIDToName, 109 ) );
    SW_EXPECT_TRUE( shapes._mapGroupToID["g"].size() == 1 && sw::ContainerUtil::contains( shapes._mapGroupToID["g"], 110 ) );
    SW_EXPECT_EQUAL( shapes._after, 111 );
}

/**
 * @brief [ReflectVisitTest] 순환 타입 A{ vector<B>, 잎 } · B{ vector<A> } 에서 A 를 먼저 물어도 B 가 잎을 품는다(B → A → 잎).
 *        순환은 컨테이너 원소를 거쳐야 하는데 반사 구조체로 지으면 원소 타입이 불완전해 서술자로 등록한다.
 */
SW_TEST_CASE( ReflectVisitTest, LeafHoldingSettlesOnTypeCycles )
{
    const sw::test::ScopedTestModule scopedModule( "TestLeafCycle" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::PropertyInfo*          pList    = sw::NestedContainerSubject::StaticType()->findProperty( sw::hashed_string( "_listInner" ) );
    SW_REQUIRE_NOT_NULL( pList );
    SW_REQUIRE_NOT_NULL( pList->_container._pWrapper );

    // 칸 배치는 원소 래퍼를 빌린 벡터 하나 뒤에 int32 하나다(값은 걷지 않고 타입 그래프만 묻는다).
    constexpr size_t                listSize = sizeof( sw::vector<sw::NestedInner> );
    const sw::NestedContainerDesc   listOfB{ sw::ContainerCategory::Sequence, nullptr, "swtest::LeafCycleB", nullptr, pList->_container._pWrapper, nullptr };
    const sw::NestedContainerDesc   listOfA{ sw::ContainerCategory::Sequence, nullptr, "swtest::LeafCycleA", nullptr, pList->_container._pWrapper, nullptr };
    const sw::PropertyDesc          arrPropertiesA[] = {
        { "_listB", "vector<swtest::LeafCycleB>", 0u, nullptr, &listOfB },
        { "_leaf", "int32", listSize },
    };
    const sw::PropertyDesc arrPropertiesB[] = {
        { "_listA", "vector<swtest::LeafCycleA>", 0u, nullptr, &listOfA },
    };
    registry.registerType( sw::TypeDesc{ "LeafCycleA", "swtest::LeafCycleA", "", "TestLeafCycle", listSize + sizeof( int32 ) }.withProperties( arrPropertiesA ) );
    registry.registerType( sw::TypeDesc{ "LeafCycleB", "swtest::LeafCycleB", "", "TestLeafCycle", listSize }.withProperties( arrPropertiesB ) );
    const sw::TypeInfo* pA = registry.findType( sw::hashed_string( "swtest::LeafCycleA" ) );
    const sw::TypeInfo* pB = registry.findType( sw::hashed_string( "swtest::LeafCycleB" ) );
    SW_REQUIRE_NOT_NULL( pA );
    SW_REQUIRE_NOT_NULL( pB );

    auto filter = []( const sw::TypeInfo&, const sw::PropertyInfo& )
    { return true; };
    auto remap = []( const int32& value, const sw::PropertyInfo& )
    { return value; };
    sw::ReflectLeafRemapVisitor<int32, decltype( filter ), decltype( remap )> remapVisitor( registry, sw::hashed_string( "int32" ), filter, remap );
    SW_EXPECT_TRUE( remapVisitor.needsVisit( *pA ) );
    SW_EXPECT_TRUE( remapVisitor.needsVisit( *pB ) );
}

SW_TEST_FILE_END()
