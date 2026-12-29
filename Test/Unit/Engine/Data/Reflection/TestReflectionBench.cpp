/**
 * @file TestReflectionBench.cpp
 * @brief 형식 1 천 개의 등록과 모듈 하나의 해제, 상속 깊이 5 의 프로퍼티 찾기, 글 인자로 부르기, 원소 1 만 개 XML 목록 읽기의 비용입니다.
 *        시간 문턱은 두지 않고 값을 로그(`ReflectionBenchTest.*`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=ReflectionBenchTest.*` 5 번, 줄마다 중앙값.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Reflection/ScopedTestModule.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"

namespace sw
{
    /** @struct XMLSerializerTestAccess @brief `XMLSerializer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct XMLSerializerTestAccess
    {
        static XMLNode findDocumentRoot( const XMLDocument& document, const TypeInfo& typeInfo ) { return XMLSerializer::findDocumentRoot( document, typeInfo ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestReflectionBench )
using namespace sw;

/**
 * @brief [ReflectionBenchTest] 프로퍼티 셋을 가진 형식 1 천 개를 두 모듈(900 · 100)로 등록하고, 작은 모듈과 큰 모듈을 차례로 내리는 비용을 잽니다.
 */
SW_TEST_CASE( ReflectionBenchTest, RegisterAndUnloadCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32        kTypeCount       = 1000;
    static constexpr int32        kSmallModuleSize = 100;
    static constexpr const utf8*  kLargeModule     = "ReflectionBenchLarge";
    static constexpr const utf8*  kSmallModule     = "ReflectionBenchSmall";
    static constexpr PropertyDesc kArrProperty[]    = { { "first", "int32", 0u }, { "second", "int32", 4u }, { "third", "int32", 8u } };

    vector<TypeInfo> listType;
    for ( int32 index = 0; index < kTypeCount; ++index )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "BenchType%#", index );
        StringBuilder<constant::buffer::kMax64> fullyQualifiedName;
        fullyQualifiedName.appendFormat( "swtest::BenchType%#", index );
        const TypeDesc desc{ name.c_str(), fullyQualifiedName.c_str(), "", index < kSmallModuleSize ? kSmallModule : kLargeModule, 16 };
        listType.push_back( TypeInfo{ desc.withProperties( kArrProperty ) } );
    }

    const test::ScopedTestModule scopedLarge( kLargeModule );
    const test::ScopedTestModule scopedSmall( kSmallModule );
    TypeRegistry&                registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
    const Stopwatch              registrationWatch;
    for ( TypeInfo& type : listType )
    {
        TypeRegistryTestAccess::registerClass( registry, std::move( type ) );
    }
    const int64 registrationNanos = registrationWatch.getElapsed().toNanoseconds();
    SW_REQUIRE_NOT_NULL( registry.findType( hashed_string( "swtest::BenchType0" ) ) );
    SW_REQUIRE_NOT_NULL( registry.findType( hashed_string( "swtest::BenchType999" ) ) );

    const Stopwatch smallWatch;
    registry.unregisterTypesByModule( kSmallModule );
    const int64 smallNanos = smallWatch.getElapsed().toNanoseconds();
    SW_EXPECT_NULL( registry.findType( hashed_string( "swtest::BenchType0" ) ) );
    SW_EXPECT_NOT_NULL( registry.findType( hashed_string( "swtest::BenchType999" ) ) );

    const Stopwatch largeWatch;
    registry.unregisterTypesByModule( kLargeModule );
    const int64 largeNanos = largeWatch.getElapsed().toNanoseconds();
    SW_EXPECT_NULL( registry.findType( hashed_string( "swtest::BenchType999" ) ) );
    SW_LOG_INFO_ID( "ReflectionBenchTest.RegisterAndUnloadCost", "register %# types: %# ns per type, unload a module of %# types: %# ns, of %# types: %# ns", kTypeCount, registrationNanos / kTypeCount,
                    kSmallModuleSize, smallNanos, kTypeCount - kSmallModuleSize, largeNanos );
}

/**
 * @brief [ReflectionBenchTest] 상속이 다섯 번 이어진 형식에서 맨 위 기반의 프로퍼티, 자기 프로퍼티, 없는 이름을 찾는 비용(ns)을 잽니다.
 */
SW_TEST_CASE( ReflectionBenchTest, FindInheritedPropertyCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32        kDepthCount    = 6; ///< 기반 하나와 그 아래 다섯
    static constexpr int32        kFindCount     = 1000000;
    static constexpr const utf8*  kModule        = "ReflectionBenchDepth";
    static constexpr PropertyDesc kArrProperty0[] = { { "depth0", "int32", 0u } };
    static constexpr PropertyDesc kArrProperty1[] = { { "depth1", "int32", 4u } };
    static constexpr PropertyDesc kArrProperty2[] = { { "depth2", "int32", 8u } };
    static constexpr PropertyDesc kArrProperty3[] = { { "depth3", "int32", 12u } };
    static constexpr PropertyDesc kArrProperty4[] = { { "depth4", "int32", 16u } };
    static constexpr PropertyDesc kArrProperty5[] = { { "depth5", "int32", 20u } };
    static constexpr TypeDesc     kArrDesc[]     = {
        TypeDesc{ "BenchDepth0", "swtest::BenchDepth0", "", kModule, 4 }.withProperties( kArrProperty0 ),
        TypeDesc{ "BenchDepth1", "swtest::BenchDepth1", "swtest::BenchDepth0", kModule, 8 }.withProperties( kArrProperty1 ),
        TypeDesc{ "BenchDepth2", "swtest::BenchDepth2", "swtest::BenchDepth1", kModule, 12 }.withProperties( kArrProperty2 ),
        TypeDesc{ "BenchDepth3", "swtest::BenchDepth3", "swtest::BenchDepth2", kModule, 16 }.withProperties( kArrProperty3 ),
        TypeDesc{ "BenchDepth4", "swtest::BenchDepth4", "swtest::BenchDepth3", kModule, 20 }.withProperties( kArrProperty4 ),
        TypeDesc{ "BenchDepth5", "swtest::BenchDepth5", "swtest::BenchDepth4", kModule, 24 }.withProperties( kArrProperty5 ),
    };
    static_assert( SW_COUNT_OF( kArrDesc ) == static_cast<size_t>( kDepthCount ) );

    const test::ScopedTestModule scopedModule( kModule );
    TypeRegistry&                registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
    for ( const TypeDesc& desc : kArrDesc )
    {
        registry.registerType( desc );
    }
    const TypeInfo* const pLeaf = registry.findType( hashed_string( "swtest::BenchDepth5" ) );
    SW_REQUIRE_NOT_NULL( pLeaf );

    const auto measure = [pLeaf]( const hashed_string& name, int32 expectedCount )
    {
        int32           foundCount = 0;
        const Stopwatch watch;
        for ( int32 index = 0; index < kFindCount; ++index )
        {
            foundCount += pLeaf->findProperty( name ) != nullptr ? 1 : 0;
        }
        const int64 nanos = watch.getElapsed().toNanoseconds() / kFindCount;
        SW_EXPECT_EQUAL( expectedCount, foundCount );
        return nanos;
    };
    const int64 rootNanos    = measure( hashed_string( "depth0" ), kFindCount );
    const int64 ownNanos     = measure( hashed_string( "depth5" ), kFindCount );
    const int64 missingNanos = measure( hashed_string( "depthNone" ), 0 );
    SW_LOG_INFO_ID( "ReflectionBenchTest.FindInheritedPropertyCost", "root property %# / own property %# / missing name %# ns", rootNanos, ownNanos, missingNanos );
}

/**
 * @brief [ReflectionBenchTest] 글 인자로 함수를 부르는 비용(ns)을 잽니다. 정수 인자와 빠진 기본 인자, 글 인자와 글 반환을 따로 잽니다.
 */
SW_TEST_CASE( ReflectionBenchTest, CallWithTextCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kCallCount = 200000;
    const TypeInfo* const  pType      = InvokeDemoSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const FunctionInfo* const pHeal     = pType->findMethod( hashed_string( "heal" ), TypeInfo::Scope::Own );
    const FunctionInfo* const pDescribe = pType->findMethod( hashed_string( "describe" ), TypeInfo::Scope::Own );
    SW_REQUIRE_NOT_NULL( pHeal );
    SW_REQUIRE_NOT_NULL( pDescribe );

    InvokeDemoSubject    subject;
    ReflectedValue       result;
    const vector<string> listAmount{ "1" };
    int32                successCount = 0;
    const Stopwatch      healWatch;
    for ( int32 index = 0; index < kCallCount; ++index )
    {
        successCount += ReflectionInvoke::callWithText( *pHeal, &subject, listAmount, &result ) == ReflectCallResult::Ok ? 1 : 0;
    }
    const int64 healNanos = healWatch.getElapsed().toNanoseconds() / kCallCount;
    SW_EXPECT_EQUAL( 100 + kCallCount, subject._hp ); // 1 에 기본 배율 1.5 를 곱해 버림하면 1 이다

    const vector<string> listPrefix{ "life" };
    const Stopwatch      describeWatch;
    for ( int32 index = 0; index < kCallCount; ++index )
    {
        successCount += ReflectionInvoke::callWithText( *pDescribe, &subject, listPrefix, &result ) == ReflectCallResult::Ok ? 1 : 0;
    }
    const int64 describeNanos = describeWatch.getElapsed().toNanoseconds() / kCallCount;
    SW_EXPECT_EQUAL( 2 * kCallCount, successCount );
    SW_LOG_INFO_ID( "ReflectionBenchTest.CallWithTextCost", "int argument + default %# / text argument + text result %# ns per call", healNanos, describeNanos );
}

/**
 * @brief [ReflectionBenchTest] 구조체 원소 1 천 · 1 만 개 목록을 든 XML 문서를 해석하는 비용과, 해석한 문서에서 형식으로 읽는 비용(원소당 ns)을 잽니다.
 * @details 두 크기의 원소당 값이 같아야 한다. 원소마다 형제를 처음부터 훑으면 원소 수를 따라 는다.
 *          자식 원소로 적는 목록 둘(부모 바로 아래에 되풀이하는 `XMLForm = Repeated`, 감싼 원소 안에 적는 `ItemElement`)도 같은 크기로 잰다 — 카탈로그 · 에셋 파일이 줄을 이렇게 적는다.
 */
SW_TEST_CASE( ReflectionBenchTest, ReadXMLListCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kArrElementCount[] = { 1000, 10000 };
    const TypeInfo* const  pType              = NestedContainerSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    for ( const int32 elementCount : kArrElementCount )
    {
        NestedContainerSubject source;
        for ( int32 index = 0; index < elementCount; ++index )
        {
            NestedInner inner;
            inner._x = index;
            source._listInner.push_back( inner );
        }
        const string xml = XMLSerializer::serialize( &source, *pType );

        XMLDocument     document;
        const Stopwatch parseWatch;
        const bool      bParsed    = document.parse( xml );
        const int64     parseNanos = parseWatch.getElapsed().toNanoseconds() / elementCount;
        SW_REQUIRE_TRUE( bParsed );

        NestedContainerSubject target;
        const Stopwatch        readWatch;
        const bool             bRead     = XMLSerializer::deserialize( &target, *pType, XMLSerializerTestAccess::findDocumentRoot( document, *pType ) ).isRead();
        const int64            readNanos = readWatch.getElapsed().toNanoseconds() / elementCount;
        SW_REQUIRE_TRUE( bRead );
        SW_REQUIRE_EQUAL( static_cast<size_t>( elementCount ), target._listInner.size() );
        SW_EXPECT_EQUAL( elementCount - 1, target._listInner.back()._x );
        SW_LOG_INFO_ID( "ReflectionBenchTest.ReadXMLListCost", "%# elements (%# bytes): parse %# / read %# ns per element", elementCount, xml.size(), parseNanos, readNanos );
    }

    struct ElementListCase
    {
        const utf8*                                     _pName;
        vector<ElementRowSubject> ElementFieldSubject::*_pList;
    };
    static const ElementListCase kArrCase[] = { { "Repeated", &ElementFieldSubject::_listClip }, { "ItemElement", &ElementFieldSubject::_listNode } };
    for ( const ElementListCase& cases : kArrCase )
    {
        for ( const int32 elementCount : kArrElementCount )
        {
            ElementFieldSubject source;
            source._source._name = hashed_string( "hips" ); // 필수 칸
            for ( int32 index = 0; index < elementCount; ++index )
            {
                ElementRowSubject row;
                row._name  = hashed_string( "row" );
                row._count = index;
                ( source.*cases._pList ).push_back( row );
            }
            XMLDocument written;
            XMLFields::writeProperties( written.appendRoot( "Row" ), source );
            const string xml = written.saveToString();

            XMLDocument     document;
            const Stopwatch parseWatch;
            const bool      bParsed    = document.parse( xml );
            const int64     parseNanos = parseWatch.getElapsed().toNanoseconds() / elementCount;
            SW_REQUIRE_TRUE( bParsed );

            ValidationContext context( "Row" );
            const Stopwatch   readWatch;
            const auto [target, bRead] = XMLFields::readProperties<ElementFieldSubject>( document.getRoot(), context );
            const int64 readNanos      = readWatch.getElapsed().toNanoseconds() / elementCount;
            SW_REQUIRE_TRUE_MSG( bRead, context.joinMessages().c_str() );
            const vector<ElementRowSubject>& listRead = target.*cases._pList;
            SW_REQUIRE_EQUAL( static_cast<size_t>( elementCount ), listRead.size() );
            SW_EXPECT_EQUAL( elementCount - 1, listRead.back()._count );
            SW_LOG_INFO_ID( "ReflectionBenchTest.ReadXMLChildListCost", "%# %# elements (%# bytes): parse %# / read %# ns per element", cases._pName, elementCount, xml.size(), parseNanos,
                            readNanos );
        }
    }
}

SW_TEST_FILE_END()
