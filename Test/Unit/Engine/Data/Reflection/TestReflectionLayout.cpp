#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/deque.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

// 접근자 프로퍼티 샘플의 바깥 저장소(헤더의 inline 정의는 모듈마다 사본이 생긴다 — 정의는 여기 한 곳). `sw` 의 정의라 감싸개 밖이다.
sw::float3 sw::ExternalStorageTestSubject::s_arrExternalPosition[4]{};

SW_TEST_FILE_BEGIN( TestReflectionLayout )

// ReflectionContainersTest · ReflectionInnerTypesTest · ReflectionBitfieldTest — 리플렉션이 보는 메모리 배치(컨테이너 래퍼 · 중첩 타입 · 비트필드).

/**
 * @brief [ReflectionContainersTest] Vector 래퍼
 */
SW_TEST_CASE( ReflectionContainersTest, VectorWrapper )
{
    sw::vector<int32>                    listVec = { 10, 20, 30 };
    sw::VectorWrapper<sw::vector<int32>> wrapper;

    SW_EXPECT_EQUAL( 3u, wrapper.getSize( &listVec ) );
    SW_EXPECT_EQUAL( 10, *static_cast<int32*>( wrapper.getElement( &listVec, 0 ) ) );
    SW_EXPECT_EQUAL( 30, *static_cast<int32*>( wrapper.getElement( &listVec, 2 ) ) );

    wrapper.addDefaultElement( &listVec );
    SW_EXPECT_EQUAL( 4u, wrapper.getSize( &listVec ) );
    SW_EXPECT_EQUAL( 0, *static_cast<int32*>( wrapper.getElement( &listVec, 3 ) ) );

    wrapper.clear( &listVec );
    SW_EXPECT_EQUAL( 0u, wrapper.getSize( &listVec ) );
}

/**
 * @brief [ReflectionContainersTest] Deque 래퍼
 */
SW_TEST_CASE( ReflectionContainersTest, DequeWrapper )
{
    sw::deque<float32>                   listDq = { 1.5f, 2.5f, 3.5f };
    sw::DequeWrapper<sw::deque<float32>> wrapper;

    SW_EXPECT_EQUAL( 3u, wrapper.getSize( &listDq ) );
    SW_EXPECT_NEAR( 2.5f, *static_cast<float32*>( wrapper.getElement( &listDq, 1 ) ), 0.001f );
}

/**
 * @brief [ReflectionContainersTest] 링 래퍼: 번호 0 이 가장 오래된 값이고, 읽어 넣기는 새것 쪽에 붙고 용량에서 거절하며, 지우기는 맨 앞만 받는다
 */
SW_TEST_CASE( ReflectionContainersTest, RingBufferWrapper )
{
    sw::RingBuffer<int32, 4>                        ring;
    sw::RingBufferWrapper<sw::RingBuffer<int32, 4>> wrapper;
    ring.push( 1 );
    ring.push( 2 );
    ring.push( 3 );
    ring.push( 4 );
    ring.push( 5 ); // 1 은 밀려났다
    SW_EXPECT_EQUAL( 4u, wrapper.getSize( &ring ) );
    SW_EXPECT_EQUAL( 2, *static_cast<int32*>( wrapper.getElement( &ring, 0 ) ) );
    SW_EXPECT_EQUAL( 5, *static_cast<int32*>( wrapper.getElement( &ring, 3 ) ) );

    // 읽어 넣은 값은 새것 쪽에 붙고, 가득 차면 거절한다(읽은 원소를 조용히 밀어내지 않는다).
    SW_EXPECT_TRUE( wrapper.removeAt( &ring, 0 ) );
    SW_EXPECT_FALSE( wrapper.removeAt( &ring, 1 ) );
    SW_EXPECT_TRUE( wrapper.appendElement( &ring, 0, [&]( void* pElement ) -> bool
    {
        *static_cast<int32*>( pElement ) = 9;
        return true;
    } ) );
    SW_EXPECT_EQUAL( 9, *static_cast<int32*>( wrapper.getElement( &ring, 3 ) ) );
    SW_EXPECT_FALSE( wrapper.appendElement( &ring, 0, [&]( void* ) -> bool
    { return true; } ) );

    wrapper.clear( &ring );
    SW_EXPECT_EQUAL( 0u, wrapper.getSize( &ring ) );
    SW_EXPECT_FALSE( wrapper.removeAt( &ring, 0 ) );
}

/**
 * @brief [ReflectionContainersTest] Set 래퍼
 */
SW_TEST_CASE( ReflectionContainersTest, SetWrapper )
{
    sw::set<int32>                 uniqueSt = { 100, 200, 300 };
    sw::SetWrapper<sw::set<int32>> wrapper;

    SW_EXPECT_EQUAL( 3u, wrapper.getSize( &uniqueSt ) );
    SW_EXPECT_EQUAL( 100, *static_cast<const int32*>( wrapper.getElementConst( &uniqueSt, 0 ) ) );
}

/**
 * @brief [ReflectionContainersTest] Map 래퍼
 */
SW_TEST_CASE( ReflectionContainersTest, MapWrapper )
{
    sw::map<sw::string, int32> mapMp = {
        {"Atk", 50},
        {"Def", 20}
    };
    sw::MapWrapper<sw::map<sw::string, int32>> wrapper;

    SW_EXPECT_EQUAL( 2u, wrapper.getSize( &mapMp ) );

    int32 elementCount{ 0 };
    wrapper.forEach( &mapMp, [&]( const void* pKPtr, const void* pVPtr )
    {
        elementCount++;
        const sw::string* pKey         = static_cast<const sw::string*>( pKPtr );
        const int32*      pFieldValue = static_cast<const int32*>( pVPtr );
        if ( *pKey == "Atk" )
            SW_EXPECT_EQUAL( 50, *pFieldValue );
        if ( *pKey == "Def" )
            SW_EXPECT_EQUAL( 20, *pFieldValue );
    } );

    SW_EXPECT_EQUAL( 2, elementCount );

    sw::string newKey   = "Speed";
    int32      newValue = 10;
    wrapper.insertKeyValue( &mapMp, &newKey, &newValue );
    SW_EXPECT_EQUAL( 3u, wrapper.getSize( &mapMp ) );
    SW_EXPECT_EQUAL( 10, mapMp["Speed"] );
}

/**
 * @brief [ReflectionContainersTest] 맵 값은 래퍼로 제자리에서 고치고, 항목은 순번으로 지운다 — 인스펙터의 맵 편집이 쓰는 길
 * @details `forEach` 는 키 · 값을 const 로만 주므로 편집은 이 길로 한다. 키는 정렬 · 해시 키라 const 로 두고 값만 고쳐 쓴다.
 */
SW_TEST_CASE( ReflectionContainersTest, MapValuesAreEditableAndEntriesErasable )
{
    sw::map<sw::string, int32> mapSortedMap = {
        {"a", 1},
        {"b", 2},
        {"c", 3}
    };
    sw::MapWrapper<sw::map<sw::string, int32>> sortedWrapper;
    sortedWrapper.forEachMutable( &mapSortedMap, [&]( const void*, void* pValue )
    { *static_cast<int32*>( pValue ) += 10; } );
    SW_EXPECT_TRUE( mapSortedMap["a"] == 11 && mapSortedMap["b"] == 12 && mapSortedMap["c"] == 13 );
    SW_EXPECT_TRUE( sortedWrapper.removeAt( &mapSortedMap, 1 ) ); // 순회 순서 두 번째 = "b"
    SW_EXPECT_EQUAL( size_t( 2 ), mapSortedMap.size() );
    SW_EXPECT_FALSE( sw::ContainerUtil::contains( mapSortedMap, sw::string( "b" ) ) );
    SW_EXPECT_FALSE( sortedWrapper.removeAt( &mapSortedMap, 2 ) );

    sw::unordered_map<int32, sw::string> mapHashMap = {
        {7, "seven"},
        {8, "eight"}
    };
    sw::UnorderedMapWrapper<sw::unordered_map<int32, sw::string>> hashWrapper;
    hashWrapper.forEachMutable( &mapHashMap, [&]( const void* pKey, void* pValue )
    {
        if ( *static_cast<const int32*>( pKey ) == 8 )
            *static_cast<sw::string*>( pValue ) = "EIGHT";
    } );
    SW_EXPECT_TRUE( mapHashMap[8] == "EIGHT" && mapHashMap[7] == "seven" );
    SW_EXPECT_TRUE( hashWrapper.removeAt( &mapHashMap, 0 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), mapHashMap.size() );
}

/**
 * @brief [ReflectionContainersTest] set 원소는 지우고 다시 넣어 고친다 — 정렬 순서가 유지되고 같은 값은 합쳐진다
 * @details 원소가 곧 정렬 키라 제자리 쓰기는 트리를 망친다(`allowsInPlaceElementWrite`). `replaceElement` 가 꺼내 고친 뒤 지우고 다시 넣는다.
 */
SW_TEST_CASE( ReflectionContainersTest, SetElementIsReplacedByEraseAndReinsert )
{
    sw::set<int32>                 uniqueSortedSet = { 1, 5, 9 };
    sw::SetWrapper<sw::set<int32>> wrapper;
    SW_EXPECT_TRUE( wrapper.replaceElement( &uniqueSortedSet, 0, [&]( void* pElement ) -> bool
    {
        *static_cast<int32*>( pElement ) = 7;
        return true;
    } ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), uniqueSortedSet.size() );
    SW_EXPECT_TRUE( *static_cast<const int32*>( wrapper.getElementConst( &uniqueSortedSet, 0 ) ) == 5 &&
                    *static_cast<const int32*>( wrapper.getElementConst( &uniqueSortedSet, 1 ) ) == 7 &&
                    *static_cast<const int32*>( wrapper.getElementConst( &uniqueSortedSet, 2 ) ) == 9 );
    // 이미 있는 값으로 고치면 하나로 합쳐진다(set 의 계약).
    SW_EXPECT_TRUE( wrapper.replaceElement( &uniqueSortedSet, 0, [&]( void* pElement ) -> bool
    {
        *static_cast<int32*>( pElement ) = 9;
        return true;
    } ) );
    SW_EXPECT_EQUAL( size_t( 2 ), uniqueSortedSet.size() );
    // 채우기가 실패하면 그대로다.
    SW_EXPECT_FALSE( wrapper.replaceElement( &uniqueSortedSet, 0, [&]( void* ) -> bool
    { return false; } ) );
    SW_EXPECT_EQUAL( size_t( 2 ), uniqueSortedSet.size() );
    SW_EXPECT_TRUE( wrapper.removeAt( &uniqueSortedSet, 0 ) );
    SW_EXPECT_TRUE( uniqueSortedSet.size() == 1 && *uniqueSortedSet.begin() == 9 );

    // 순서 컨테이너는 제자리 쓰기 · 순번 지우기, 고정 배열은 지우지 못한다.
    sw::vector<int32>                    listValue = { 3, 4, 5 };
    sw::VectorWrapper<sw::vector<int32>> vectorWrapper;
    SW_EXPECT_TRUE( vectorWrapper.replaceElement( &listValue, 1, [&]( void* pElement ) -> bool
    {
        *static_cast<int32*>( pElement ) = 40;
        return true;
    } ) );
    SW_EXPECT_TRUE( vectorWrapper.removeAt( &listValue, 0 ) );
    SW_EXPECT_TRUE( listValue.size() == 2 && listValue[0] == 40 && listValue[1] == 5 );
    sw::array<int32, 2>                   arrValue = { 1, 2 };
    sw::ArrayWrapper<sw::array<int32, 2>> arrayWrapper;
    SW_EXPECT_FALSE( arrayWrapper.removeAt( &arrValue, 0 ) );
}

/**
 * @brief [ReflectionContainersTest] 추가 컨테이너 래퍼
 */
SW_TEST_CASE( ReflectionContainersTest, AdditionalContainerWrappers )
{

    sw::array<int32, 4>                   arrValue = { 1, 2, 3, 4 };
    sw::ArrayWrapper<sw::array<int32, 4>> arrWrapper;
    SW_EXPECT_EQUAL( 4u, arrWrapper.getSize( &arrValue ) );
    SW_EXPECT_EQUAL( 3, *static_cast<int32*>( arrWrapper.getElement( &arrValue, 2 ) ) );

    sw::unordered_set<sw::string>                          uniqueUSet = { "alpha", "beta" };
    sw::UnorderedSetWrapper<sw::unordered_set<sw::string>> uSetWrapper;
    SW_EXPECT_EQUAL( 2u, uSetWrapper.getSize( &uniqueUSet ) );

    sw::unordered_map<sw::string, int32> mapUMap = {
        { "Hp", 100 }
    };
    sw::UnorderedMapWrapper<sw::unordered_map<sw::string, int32>> uMapWrapper;
    SW_EXPECT_EQUAL( 1u, uMapWrapper.getSize( &mapUMap ) );
    SW_EXPECT_EQUAL( sizeof( sw::string ), uMapWrapper.getKeySize() );
    SW_EXPECT_EQUAL( sizeof( int32 ), uMapWrapper.getValueSize() );
}

/**
 * @brief [ReflectionContainersTest] 맵에 넣기 전의 임시 항목은 키 · 값 형식의 정렬로 잡혀 기본 생성되고, 다시 쓸 때 기본값으로 돌아간다
 * @details 변이: 임시 항목을 `max_align_t` 나 `vector<uint8>` 로 잡으면 정렬이 64 인 값이 어긋난 주소에 놓일 수 있다.
 */
SW_TEST_CASE( ReflectionContainersTest, StagedMapEntryUsesTheTypeAlignment )
{
    struct alignas( 64 ) WideValue
    {
        int32 _value{ 7 };
    };
    sw::UnorderedMapWrapper<sw::unordered_map<int32, WideValue>> wrapper;
    SW_EXPECT_EQUAL( alignof( int32 ), wrapper.getKeyAlignment() );
    SW_EXPECT_EQUAL( size_t( 64 ), wrapper.getValueAlignment() );

    sw::StagedMapEntry entry{ wrapper };
    SW_EXPECT_EQUAL( size_t( 0 ), static_cast<size_t>( reinterpret_cast<uintptr_t>( entry.getValue() ) % 64 ) );
    SW_EXPECT_EQUAL( 7, static_cast<WideValue*>( entry.getValue() )->_value );
    static_cast<WideValue*>( entry.getValue() )->_value = 9;
    entry.reset();
    SW_EXPECT_EQUAL( 7, static_cast<WideValue*>( entry.getValue() )->_value );
}

/**
 * @brief [ReflectionInnerTypesTest] 외부 구조체 조회
 */
SW_TEST_CASE( ReflectionInnerTypesTest, FindOuterStruct )
{
    const sw::TypeInfo* pTypeInfoFullyQualifiedName =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::InnerNamespaceForTest::OuterStruct" ) );
    SW_EXPECT_TRUE( pTypeInfoFullyQualifiedName != nullptr );

    const sw::TypeInfo* pTypeInfoShort =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "OuterStruct" ) );
    SW_EXPECT_TRUE( pTypeInfoShort != nullptr );

    if ( pTypeInfoFullyQualifiedName == nullptr )
        return;

    sw::InnerNamespaceForTest::OuterStruct instance;
    instance._outerValue = 123;

    const sw::PropertyInfo* pProp = pTypeInfoFullyQualifiedName->findProperty( sw::hashed_string( "_outerValue" ) );
    SW_EXPECT_TRUE( pProp != nullptr );
    if ( pProp != nullptr )
        SW_EXPECT_EQUAL( 123, *pProp->getValuePointer<int32>( &instance ) );
}

/**
 * @brief [ReflectionInnerTypesTest] 내부 구조체 조회
 */
SW_TEST_CASE( ReflectionInnerTypesTest, FindInnerStruct )
{
    const sw::TypeInfo* pTypeInfoFullyQualifiedName =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::InnerNamespaceForTest::OuterStruct::InnerStruct" ) );
    SW_EXPECT_TRUE( pTypeInfoFullyQualifiedName != nullptr );

    const sw::TypeInfo* pTypeInfoShort =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "InnerStruct" ) );
    SW_EXPECT_TRUE( pTypeInfoShort != nullptr );

    if ( pTypeInfoFullyQualifiedName == nullptr )
        return;

    sw::InnerNamespaceForTest::OuterStruct::InnerStruct instance;
    instance._innerData = "TestNested";
    instance._score     = 9.5f;

    const sw::PropertyInfo* pPropData  = pTypeInfoFullyQualifiedName->findProperty( sw::hashed_string( "_innerData" ) );
    const sw::PropertyInfo* pPropScore = pTypeInfoFullyQualifiedName->findProperty( sw::hashed_string( "_score" ) );
    SW_EXPECT_TRUE( pPropData != nullptr );
    SW_EXPECT_TRUE( pPropScore != nullptr );

    if ( pPropData && pPropScore )
    {
        SW_EXPECT_EQUAL( sw::string( "TestNested" ), *pPropData->getValuePointer<sw::string>( &instance ) );
        SW_EXPECT_NEAR( 9.5f, *pPropScore->getValuePointer<float32>( &instance ), 0.001f );
    }
}

/**
 * @brief [ReflectionInnerTypesTest] 내부 클래스 조회
 */
SW_TEST_CASE( ReflectionInnerTypesTest, FindInnerClass )
{
    const sw::TypeInfo* pTypeInfoFullyQualifiedName =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::InnerNamespaceForTest::OuterStruct::InnerClass" ) );
    SW_EXPECT_TRUE( pTypeInfoFullyQualifiedName != nullptr );

    const sw::TypeInfo* pTypeInfoShort =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "InnerClass" ) );
    SW_EXPECT_TRUE( pTypeInfoShort != nullptr );

    if ( pTypeInfoFullyQualifiedName == nullptr )
        return;

    sw::InnerNamespaceForTest::OuterStruct::InnerClass instance;
    const sw::PropertyInfo*                            pPropID = pTypeInfoFullyQualifiedName->findProperty( sw::hashed_string( "_id" ) );
    SW_EXPECT_TRUE( pPropID != nullptr );
    if ( pPropID != nullptr )
    {
        int64 newID = 8888;
        pPropID->setValue( &instance, newID );
        SW_EXPECT_EQUAL( 8888, *pPropID->getValuePointer<int64>( &instance ) );
    }
}

/**
 * @brief [ReflectionInnerTypesTest] private 중첩 구조체 · 열거형도 등록되고, 바깥 형식의 칸으로 값을 읽는다
 */
SW_TEST_CASE( ReflectionInnerTypesTest, FindHiddenNestedTypes )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo*     pRecord  = registry.findType( sw::hashed_string( "sw::InnerNamespaceForTest::HiddenNestedOwner::HiddenNestedRecord" ) );
    SW_REQUIRE_TRUE( pRecord != nullptr );
    SW_EXPECT_TRUE( pRecord->findProperty( sw::hashed_string( "_count" ) ) != nullptr );
    const sw::EnumInfo* pMode = registry.findEnum( sw::hashed_string( "sw::InnerNamespaceForTest::HiddenNestedOwner::HiddenNestedMode" ) );
    SW_REQUIRE_TRUE( pMode != nullptr );
    SW_EXPECT_EQUAL( sw::string( "Busy" ), sw::string( pMode->getCStringByValue( 1 ) ) );

    const sw::TypeInfo* pOwner = registry.findType( sw::hashed_string( "sw::InnerNamespaceForTest::HiddenNestedOwner" ) );
    SW_REQUIRE_TRUE( pOwner != nullptr );
    const sw::PropertyInfo* pRecordProp = pOwner->findProperty( sw::hashed_string( "_record" ) );
    SW_REQUIRE_TRUE( pRecordProp != nullptr );
    const sw::InnerNamespaceForTest::HiddenNestedOwner owner;
    const sw::PropertyInfo*                            pCountProp = pRecord->findProperty( sw::hashed_string( "_count" ) );
    SW_REQUIRE_TRUE( pCountProp != nullptr );
    const void* pRecordValue = pRecordProp->getValuePointer<char>( &owner );
    SW_EXPECT_EQUAL( 7, *pCountProp->getValuePointer<int32>( pRecordValue ) );
}

/**
 * @brief [ReflectionInnerTypesTest] 내부 enum 조회
 */
SW_TEST_CASE( ReflectionInnerTypesTest, FindInnerEnum )
{
    const sw::EnumInfo* pEnumInfoFullyQualifiedName =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findEnum( sw::hashed_string( "sw::InnerNamespaceForTest::OuterStruct::InnerEnum" ) );
    SW_EXPECT_TRUE( pEnumInfoFullyQualifiedName != nullptr );

    // 중첩 열거의 등록 이름은 바깥 형식을 포함한다(잎 이름만으로는 다른 형식의 같은 이름과 겹친다).
    const sw::EnumInfo* pEnumInfoScoped =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findEnum( sw::hashed_string( "OuterStruct::InnerEnum" ) );
    SW_EXPECT_TRUE( pEnumInfoScoped == pEnumInfoFullyQualifiedName );
    SW_EXPECT_TRUE( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findEnum( sw::hashed_string( "InnerEnum" ) ) == nullptr );

    if ( pEnumInfoFullyQualifiedName == nullptr )
        return;

    SW_EXPECT_TRUE( pEnumInfoFullyQualifiedName->_bIsBitFlag );
    uint32     combined = 1 | 4;
    sw::string flagString{ pEnumInfoFullyQualifiedName->getFlagsStringByValue( combined ) };
    SW_EXPECT_TRUE( flagString.find( "OptionA" ) != sw::string::npos );
    SW_EXPECT_TRUE( flagString.find( "OptionC" ) != sw::string::npos );
}

/**
 * @brief [ReflectionInnerTypesTest] 내부 구조체 직렬화 라운드트립
 */
SW_TEST_CASE( ReflectionInnerTypesTest, InnerStructSerializationRoundtrip )
{
    const sw::TypeInfo* pTypeInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::InnerNamespaceForTest::OuterStruct::InnerStruct" ) );
    SW_EXPECT_TRUE( pTypeInfo != nullptr );
    if ( pTypeInfo == nullptr )
        return;

    sw::InnerNamespaceForTest::OuterStruct::InnerStruct sourceInner;
    sourceInner._innerData = "SerializationTest";
    sourceInner._score     = 12.34f;

    sw::string json = sw::JSONSerializer::serialize( &sourceInner, *pTypeInfo ).value();
    SW_EXPECT_TRUE( json.empty() == false );

    sw::InnerNamespaceForTest::OuterStruct::InnerStruct destinationJSON;
    bool                                                bJSONOk = sw::JSONSerializer::deserialize( &destinationJSON, *pTypeInfo, json ).isRead();
    SW_EXPECT_TRUE( bJSONOk );
    SW_EXPECT_EQUAL( sw::string( "SerializationTest" ), destinationJSON._innerData );
    SW_EXPECT_NEAR( 12.34f, destinationJSON._score, 0.01f );

    sw::string xml = sw::XMLSerializer::serialize( &sourceInner, *pTypeInfo );
    SW_EXPECT_TRUE( xml.empty() == false );

    sw::InnerNamespaceForTest::OuterStruct::InnerStruct destinationXML;
    bool                                                bXMLOk = sw::XMLSerializer::deserialize( &destinationXML, *pTypeInfo, xml ).isRead();
    SW_EXPECT_TRUE( bXMLOk );
    SW_EXPECT_EQUAL( sw::string( "SerializationTest" ), destinationXML._innerData );
    SW_EXPECT_NEAR( 12.34f, destinationXML._score, 0.01f );
}

/**
 * @brief [ReflectionBitfieldTest] 비트필드 프로퍼티 메타데이터 및 오프셋/마스크 검증
 */
SW_TEST_CASE( ReflectionBitfieldTest, BitfieldPropertyMetadata )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::BitfieldTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    const sw::PropertyInfo* pPropActive = pType->findProperty( sw::hashed_string( "_bActive" ) );
    SW_REQUIRE_NOT_NULL( pPropActive );
    SW_EXPECT_EQUAL( SW_TRUE, pPropActive->_bIsBitField );
    SW_EXPECT_EQUAL( 0x01, pPropActive->getBitMask() );

    const sw::PropertyInfo* pPropInvuln = pType->findProperty( sw::hashed_string( "_bInvulnerable" ) );
    SW_REQUIRE_NOT_NULL( pPropInvuln );
    SW_EXPECT_EQUAL( SW_TRUE, pPropInvuln->_bIsBitField );
    SW_EXPECT_EQUAL( 0x02, pPropInvuln->getBitMask() );

    const sw::PropertyInfo* pPropCanJump = pType->findProperty( sw::hashed_string( "_bCanJump" ) );
    SW_REQUIRE_NOT_NULL( pPropCanJump );
    SW_EXPECT_EQUAL( SW_TRUE, pPropCanJump->_bIsBitField );
    SW_EXPECT_EQUAL( 0x04, pPropCanJump->getBitMask() );

    const sw::PropertyInfo* pPropScore = pType->findProperty( sw::hashed_string( "_score" ) );
    SW_REQUIRE_NOT_NULL( pPropScore );
    SW_EXPECT_EQUAL( SW_FALSE, pPropScore->_bIsBitField );
    SW_EXPECT_EQUAL( 0xFF, pPropScore->getBitMask() );
}

/**
 * @brief [ReflectionBitfieldTest] 비트필드 getValue/setValue 독립성 검증
 */
SW_TEST_CASE( ReflectionBitfieldTest, BitfieldGetSetValue )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::BitfieldTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    const sw::PropertyInfo* pPropActive  = pType->findProperty( sw::hashed_string( "_bActive" ) );
    const sw::PropertyInfo* pPropInvuln  = pType->findProperty( sw::hashed_string( "_bInvulnerable" ) );
    const sw::PropertyInfo* pPropCanJump = pType->findProperty( sw::hashed_string( "_bCanJump" ) );
    SW_REQUIRE_NOT_NULL( pPropActive );
    SW_REQUIRE_NOT_NULL( pPropInvuln );
    SW_REQUIRE_NOT_NULL( pPropCanJump );

    sw::BitfieldTestSubject subject;
    SW_EXPECT_EQUAL( SW_FALSE, subject._bActive );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bInvulnerable );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bCanJump );

    // 1) _bActive = SW_TRUE
    pPropActive->setValue<bool>( &subject, true );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bActive );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bInvulnerable );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bCanJump );
    SW_EXPECT_TRUE( pPropActive->getValue<bool>( &subject ) );
    SW_EXPECT_FALSE( pPropInvuln->getValue<bool>( &subject ) );

    // 2) _bCanJump = true (인접 비트 _bActive 유지 검증)
    pPropCanJump->setValue<bool>( &subject, true );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bActive );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bInvulnerable );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bCanJump );
    SW_EXPECT_TRUE( pPropCanJump->getValue<bool>( &subject ) );

    // 3) _bActive = SW_FALSE
    pPropActive->setValue<bool>( &subject, false );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bActive );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bInvulnerable );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bCanJump );
    SW_EXPECT_FALSE( pPropActive->getValue<bool>( &subject ) );
    SW_EXPECT_TRUE( pPropCanJump->getValue<bool>( &subject ) );
}

/**
 * @brief [ReflectionBitfieldTest] 비트필드 깃발 칸을 수(0/1)로 읽는다 — 자동화 감시 값 `Object.Property` 가 쓰는 길
 * @details 비트필드는 값 주소가 없어 `readNumber` 로는 못 읽는다(melee_duel 의 `ExplosiveBarrelComponent._bExploded` 가 그렇게 졌다).
 */
SW_TEST_CASE( ReflectionBitfieldTest, BitfieldReadsAsObjectNumber )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::BitfieldTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pPropCanJump = pType->findProperty( sw::hashed_string( "_bCanJump" ) );
    const sw::PropertyInfo* pPropScore   = pType->findProperty( sw::hashed_string( "_score" ) );
    SW_REQUIRE_NOT_NULL( pPropCanJump );
    SW_REQUIRE_NOT_NULL( pPropScore );

    sw::BitfieldTestSubject       subject;
    const sw::ReflectBuiltinIndex flagIndex = sw::ReflectBuiltinInfo::findBuiltinIndex( pPropCanJump->_typeName, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    float64                       number    = -1.0;
    SW_EXPECT_TRUE( pPropCanJump->readObjectNumber( flagIndex, &subject, number ) );
    SW_EXPECT_NEAR( 0.0, number, 1e-9 );

    subject._bCanJump = SW_TRUE;
    SW_EXPECT_TRUE( pPropCanJump->readObjectNumber( flagIndex, &subject, number ) );
    SW_EXPECT_NEAR( 1.0, number, 1e-9 );

    // 비트필드가 아닌 수 칸은 그대로 수다.
    SW_EXPECT_TRUE( pPropScore->readObjectNumber( sw::ReflectBuiltinInfo::findBuiltinIndex( pPropScore->_typeName, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ), &subject, number ) );
    SW_EXPECT_NEAR( 100.0, number, 1e-9 );
}

/**
 * @brief [ReflectionBitfieldTest] 비트필드 깃발 칸에 수를 쓰면 그 비트만 바뀐다 — 시퀀서 값 트랙이 쓰는 길(`PropertyInfo::writeObjectNumber`)
 */
SW_TEST_CASE( ReflectionBitfieldTest, BitfieldWritesAsObjectNumber )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::BitfieldTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pPropCanJump = pType->findProperty( sw::hashed_string( "_bCanJump" ) );
    const sw::PropertyInfo* pPropScore   = pType->findProperty( sw::hashed_string( "_score" ) );
    SW_REQUIRE_NOT_NULL( pPropCanJump );
    SW_REQUIRE_NOT_NULL( pPropScore );

    sw::BitfieldTestSubject subject;
    subject._bActive                        = SW_TRUE;
    const sw::ReflectBuiltinIndex flagIndex = sw::ReflectBuiltinInfo::findBuiltinIndex( pPropCanJump->_typeName, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_EXPECT_TRUE( pPropCanJump->writeObjectNumber( flagIndex, &subject, 1.0 ) );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bCanJump );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bActive ); // 같은 바이트의 이웃 비트는 그대로다

    float64 number = -1.0;
    SW_EXPECT_TRUE( pPropCanJump->writeObjectNumber( flagIndex, &subject, 0.0 ) );
    SW_EXPECT_TRUE( pPropCanJump->readObjectNumber( flagIndex, &subject, number ) );
    SW_EXPECT_NEAR( 0.0, number, 1e-9 );

    SW_EXPECT_TRUE( pPropScore->writeObjectNumber( sw::ReflectBuiltinInfo::findBuiltinIndex( pPropScore->_typeName, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ), &subject, 42.0 ) );
    SW_EXPECT_TRUE( pPropScore->readObjectNumber( sw::ReflectBuiltinInfo::findBuiltinIndex( pPropScore->_typeName, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ), &subject, number ) );
    SW_EXPECT_NEAR( 42.0, number, 1e-9 );
}

/**
 * @brief [ReflectionBitfieldTest] 비트필드 JSON, XML, Binary 직렬화 라운드트립 검증
 */
SW_TEST_CASE( ReflectionBitfieldTest, BitfieldSerializationRoundtrip )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::BitfieldTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    sw::BitfieldTestSubject source;
    source._bActive       = SW_TRUE;
    source._bInvulnerable = SW_FALSE;
    source._bCanJump      = SW_TRUE;
    source._score         = 777;

    // 1) JSON 직렬화 & 역직렬화
    const sw::string json = sw::JSONSerializer::serialize( &source, *pType ).value();
    SW_EXPECT_TRUE( json.find( "_bActive" ) != sw::string::npos );
    SW_EXPECT_TRUE( json.find( "_bCanJump" ) != sw::string::npos );

    sw::BitfieldTestSubject jsonTarget;
    SW_EXPECT_TRUE( sw::JSONSerializer::deserialize( &jsonTarget, *pType, json ).isRead() );
    SW_EXPECT_EQUAL( SW_TRUE, jsonTarget._bActive );
    SW_EXPECT_EQUAL( SW_FALSE, jsonTarget._bInvulnerable );
    SW_EXPECT_EQUAL( SW_TRUE, jsonTarget._bCanJump );
    SW_EXPECT_EQUAL( 777, jsonTarget._score );

    // 2) XML 직렬화 & 역직렬화
    const sw::string        xml = sw::XMLSerializer::serialize( &source, *pType );
    sw::BitfieldTestSubject xmlTarget;
    SW_EXPECT_TRUE( sw::XMLSerializer::deserialize( &xmlTarget, *pType, xml ).isRead() );
    SW_EXPECT_EQUAL( SW_TRUE, xmlTarget._bActive );
    SW_EXPECT_EQUAL( SW_FALSE, xmlTarget._bInvulnerable );
    SW_EXPECT_EQUAL( SW_TRUE, xmlTarget._bCanJump );
    SW_EXPECT_EQUAL( 777, xmlTarget._score );

    // 3) Binary 직렬화 & 역직렬화
    sw::vector<uint8> listBin;
    SW_EXPECT_TRUE( sw::BinarySerializer::serialize( &source, *pType, listBin ) );
    sw::BitfieldTestSubject binTarget;
    SW_EXPECT_TRUE( sw::BinarySerializer::deserialize( &binTarget, *pType, listBin.data(), listBin.size() ).isRead() );
    SW_EXPECT_EQUAL( SW_TRUE, binTarget._bActive );
    SW_EXPECT_EQUAL( SW_FALSE, binTarget._bInvulnerable );
    SW_EXPECT_EQUAL( SW_TRUE, binTarget._bCanJump );
    SW_EXPECT_EQUAL( 777, binTarget._score );
}

/**
 * @brief [ReflectionBitfieldTest] uint16, uint32, uint64 비트필드 플래그 getValue/setValue 독립성 검증
 */
SW_TEST_CASE( ReflectionBitfieldTest, WideBitfieldGetSetValue )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::WideBitfieldTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    const sw::PropertyInfo* pProp16A = pType->findProperty( sw::hashed_string( "_bFlag16_A" ) );
    const sw::PropertyInfo* pProp16B = pType->findProperty( sw::hashed_string( "_bFlag16_B" ) );
    const sw::PropertyInfo* pProp32A = pType->findProperty( sw::hashed_string( "_bFlag32_A" ) );
    const sw::PropertyInfo* pProp32B = pType->findProperty( sw::hashed_string( "_bFlag32_B" ) );
    const sw::PropertyInfo* pProp64A = pType->findProperty( sw::hashed_string( "_bFlag64_A" ) );
    const sw::PropertyInfo* pProp64B = pType->findProperty( sw::hashed_string( "_bFlag64_B" ) );

    SW_REQUIRE_NOT_NULL( pProp16A );
    SW_REQUIRE_NOT_NULL( pProp16B );
    SW_REQUIRE_NOT_NULL( pProp32A );
    SW_REQUIRE_NOT_NULL( pProp32B );
    SW_REQUIRE_NOT_NULL( pProp64A );
    SW_REQUIRE_NOT_NULL( pProp64B );

    SW_EXPECT_EQUAL( SW_TRUE, pProp16A->_bIsBitField );
    SW_EXPECT_EQUAL( SW_TRUE, pProp16B->_bIsBitField );
    SW_EXPECT_EQUAL( SW_TRUE, pProp32A->_bIsBitField );
    SW_EXPECT_EQUAL( SW_TRUE, pProp32B->_bIsBitField );
    SW_EXPECT_EQUAL( SW_TRUE, pProp64A->_bIsBitField );
    SW_EXPECT_EQUAL( SW_TRUE, pProp64B->_bIsBitField );

    sw::WideBitfieldTestSubject subject;

    // 1) uint16 비트필드 쓰기 및 읽기
    pProp16A->setValue<bool>( &subject, true );
    pProp16B->setValue<bool>( &subject, false );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag16_A );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bFlag16_B );
    SW_EXPECT_TRUE( pProp16A->getValue<bool>( &subject ) );
    SW_EXPECT_FALSE( pProp16B->getValue<bool>( &subject ) );

    // 2) uint32 비트필드 쓰기 및 읽기
    pProp32A->setValue<bool>( &subject, false );
    pProp32B->setValue<bool>( &subject, true );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bFlag32_A );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag32_B );
    SW_EXPECT_FALSE( pProp32A->getValue<bool>( &subject ) );
    SW_EXPECT_TRUE( pProp32B->getValue<bool>( &subject ) );

    // 3) uint64 비트필드 쓰기 및 읽기
    pProp64A->setValue<bool>( &subject, true );
    pProp64B->setValue<bool>( &subject, true );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag64_A );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag64_B );
    SW_EXPECT_TRUE( pProp64A->getValue<bool>( &subject ) );
    SW_EXPECT_TRUE( pProp64B->getValue<bool>( &subject ) );

    // 4) 독립성 검증: uint16_B를 true로 수정해도 다른 필드 영향 없음
    pProp16B->setValue<bool>( &subject, true );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag16_A );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag16_B );
    SW_EXPECT_EQUAL( SW_FALSE, subject._bFlag32_A );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag32_B );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag64_A );
    SW_EXPECT_EQUAL( SW_TRUE, subject._bFlag64_B );
}

/**
 * @brief [ReflectionBitfieldTest] uint16, uint32, uint64 비트필드 플래그 JSON, XML, Binary 직렬화 라운드트립 검증
 */
SW_TEST_CASE( ReflectionBitfieldTest, WideBitfieldSerializationRoundtrip )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::WideBitfieldTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    sw::WideBitfieldTestSubject source;
    source._bFlag16_A = SW_TRUE;
    source._bFlag16_B = SW_FALSE;
    source._bFlag32_A = SW_FALSE;
    source._bFlag32_B = SW_TRUE;
    source._bFlag64_A = SW_TRUE;
    source._bFlag64_B = SW_TRUE;

    // 1) JSON 직렬화 & 역직렬화
    const sw::string            json = sw::JSONSerializer::serialize( &source, *pType ).value();
    sw::WideBitfieldTestSubject jsonTarget;
    SW_EXPECT_TRUE( sw::JSONSerializer::deserialize( &jsonTarget, *pType, json ).isRead() );
    SW_EXPECT_EQUAL( SW_TRUE, jsonTarget._bFlag16_A );
    SW_EXPECT_EQUAL( SW_FALSE, jsonTarget._bFlag16_B );
    SW_EXPECT_EQUAL( SW_FALSE, jsonTarget._bFlag32_A );
    SW_EXPECT_EQUAL( SW_TRUE, jsonTarget._bFlag32_B );
    SW_EXPECT_EQUAL( SW_TRUE, jsonTarget._bFlag64_A );
    SW_EXPECT_EQUAL( SW_TRUE, jsonTarget._bFlag64_B );

    // 2) XML 직렬화 & 역직렬화
    const sw::string            xml = sw::XMLSerializer::serialize( &source, *pType );
    sw::WideBitfieldTestSubject xmlTarget;
    SW_EXPECT_TRUE( sw::XMLSerializer::deserialize( &xmlTarget, *pType, xml ).isRead() );
    SW_EXPECT_EQUAL( SW_TRUE, xmlTarget._bFlag16_A );
    SW_EXPECT_EQUAL( SW_FALSE, xmlTarget._bFlag16_B );
    SW_EXPECT_EQUAL( SW_FALSE, xmlTarget._bFlag32_A );
    SW_EXPECT_EQUAL( SW_TRUE, xmlTarget._bFlag32_B );
    SW_EXPECT_EQUAL( SW_TRUE, xmlTarget._bFlag64_A );
    SW_EXPECT_EQUAL( SW_TRUE, xmlTarget._bFlag64_B );

    // 3) Binary 직렬화 & 역직렬화
    sw::vector<uint8> listBin;
    SW_EXPECT_TRUE( sw::BinarySerializer::serialize( &source, *pType, listBin ) );
    sw::WideBitfieldTestSubject binTarget;
    SW_EXPECT_TRUE( sw::BinarySerializer::deserialize( &binTarget, *pType, listBin.data(), listBin.size() ).isRead() );
    SW_EXPECT_EQUAL( SW_TRUE, binTarget._bFlag16_A );
    SW_EXPECT_EQUAL( SW_FALSE, binTarget._bFlag16_B );
    SW_EXPECT_EQUAL( SW_FALSE, binTarget._bFlag32_A );
    SW_EXPECT_EQUAL( SW_TRUE, binTarget._bFlag32_B );
    SW_EXPECT_EQUAL( SW_TRUE, binTarget._bFlag64_A );
    SW_EXPECT_EQUAL( SW_TRUE, binTarget._bFlag64_B );
}

/**
 * @brief 고정 배열 래퍼는 순번의 칸을 채우고, 칸이 없으면 거절한다 — 마지막 칸에 덮어쓰지 않는다.
 * @details `ISequenceContainerWrapper::appendElement` 의 기본 구현은 `addDefaultElement` 로 자리를 만들고 마지막 칸에 쓴다. 고정 배열은
 *          자라지 않으므로 그것을 물려받으면 들어오는 원소가 전부 한 칸에 덮어써진다. 칸보다 많은 원소는 거절하고 읽기 콜백도 부르지 않는다.
 */
SW_TEST_CASE( ReflectionContainersTest, FixedArrayFillsTheSlotOfEachElement )
{
    sw::array<int32, 4>                   arrValue = { 1, 2, 3, 4 };
    sw::ArrayWrapper<sw::array<int32, 4>> arrWrapper;

    int32 nextValue{ 10 };
    for ( size_t elementIndex = 0; elementIndex < 4; ++elementIndex )
    {
        const bool bAppended = arrWrapper.appendElement( &arrValue, elementIndex, SW_DELEGATE_LAMBDA( sw::ElementFillDelegate, [&]( void* pElement ) -> bool
        {
            *static_cast<int32*>( pElement ) = nextValue++;
            return true;
        } ) );
        SW_EXPECT_TRUE( bAppended );
    }
    SW_EXPECT_TRUE( arrValue[0] == 10 && arrValue[1] == 11 && arrValue[2] == 12 && arrValue[3] == 13 );

    bool       bFillCalled = false;
    const bool bOverflow   = arrWrapper.appendElement( &arrValue, 4, SW_DELEGATE_LAMBDA( sw::ElementFillDelegate, [&]( void* pElement ) -> bool
      {
        bFillCalled                      = true;
        *static_cast<int32*>( pElement ) = 999;
        return true;
    } ) );
    SW_EXPECT_FALSE_MSG( bOverflow, "고정 배열의 칸보다 많은 원소를 받았다고 답하면 안 됩니다" );
    SW_EXPECT_FALSE_MSG( bFillCalled, "거절했는데 읽기 콜백이 불렸습니다" );
    SW_EXPECT_EQUAL( 13, arrValue[3] );
    SW_EXPECT_EQUAL( 4u, arrWrapper.getSize( &arrValue ) );
}

/**
 * @brief [ReflectionContainersTest] `EnumArray<E, T>` 프로퍼티는 열거자 → 값 맵으로 세 형식에서 왕복하고, 텍스트 키는 열거자 이름이다
 * @details 칸은 열거자마다 하나로 고정이라 추가 · 지우기가 없고(`isFixedSize`), 파일에 없는 칸은 기본값으로 읽힌다. 순서가 아니라 이름으로 찾으므로
 *          파일의 항목 순서가 달라도 제 칸에 들어가고, 모르는 열거자 이름은 그 항목만 버린다.
 */
SW_TEST_CASE( ReflectionContainersTest, EnumArrayRoundTripsAsEnumeratorMap )
{
    const sw::TypeInfo* pType = sw::EnumArraySubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pScore = pType->findProperty( "_arrScore" );
    SW_REQUIRE_NOT_NULL( pScore );
    SW_REQUIRE_NOT_NULL( pScore->_container._pWrapper );
    const sw::IMapContainerWrapper* pMap = pScore->_container._pWrapper->asMap();
    SW_REQUIRE_NOT_NULL( pMap );
    SW_EXPECT_TRUE( pMap->isFixedSize() );

    sw::EnumArraySubject source;
    source._arrScore[sw::TestTrailingCountEnum::Alpha] = 5;
    source._arrScore[sw::TestTrailingCountEnum::Beta]  = -2;
    source._arrScore[sw::TestTrailingCountEnum::Gamma] = 900;
    source._after                                      = 42;
    SW_EXPECT_EQUAL( size_t( 3 ), pMap->getSize( &source._arrScore ) );
    SW_EXPECT_FALSE( pMap->removeAt( &source._arrScore, 0 ) );

    const auto isSame = []( const sw::EnumArraySubject& subject )
    {
        return subject._arrScore[sw::TestTrailingCountEnum::Alpha] == 5 && subject._arrScore[sw::TestTrailingCountEnum::Beta] == -2 &&
               subject._arrScore[sw::TestTrailingCountEnum::Gamma] == 900 && subject._after == 42;
    };

    const sw::string     xml = sw::XMLSerializer::serialize( &source, *pType );
    sw::EnumArraySubject fromXML;
    SW_EXPECT_TRUE_MSG( sw::XMLSerializer::deserialize( &fromXML, *pType, xml ).isRead(), xml.c_str() );
    SW_EXPECT_TRUE_MSG( isSame( fromXML ), xml.c_str() );
    SW_EXPECT_TRUE_MSG( xml.find( "\"Gamma\"" ) != sw::string::npos, xml.c_str() ); // 키는 열거자 이름이다
    SW_EXPECT_TRUE_MSG( xml.find( "\"Count\"" ) == sw::string::npos, xml.c_str() ); // 개수 표식은 칸이 아니다

    const sw::string     json = sw::JSONSerializer::serialize( &source, *pType ).value();
    sw::EnumArraySubject fromJSON;
    SW_EXPECT_TRUE_MSG( sw::JSONSerializer::deserialize( &fromJSON, *pType, json ).isRead(), json.c_str() );
    SW_EXPECT_TRUE_MSG( isSame( fromJSON ), json.c_str() );

    sw::vector<uint8> bytes;
    SW_EXPECT_TRUE( sw::BinarySerializer::serialize( &source, *pType, bytes ) );
    sw::EnumArraySubject fromBinary;
    SW_EXPECT_TRUE( sw::BinarySerializer::deserialize( &fromBinary, *pType, bytes.data(), bytes.size() ).isRead() );
    SW_EXPECT_TRUE( isSame( fromBinary ) );

    // 첫 항목(Alpha)을 빼도 나머지는 이름으로 제 칸을 찾고, 빠진 칸은 기본값이다(읽기 전 값 77 이 남지 않는다).
    sw::string   partial    = xml;
    const size_t alphaBegin = partial.find( "<entry key=\"Alpha\"" );
    SW_REQUIRE_TRUE( alphaBegin != sw::string::npos );
    const size_t nextEntry = partial.find( "<entry", alphaBegin + 1 );
    SW_REQUIRE_TRUE( nextEntry != sw::string::npos );
    partial.erase( alphaBegin, nextEntry - alphaBegin );
    sw::EnumArraySubject fromPartial;
    fromPartial._arrScore[sw::TestTrailingCountEnum::Alpha] = 77;
    SW_EXPECT_TRUE_MSG( sw::XMLSerializer::deserialize( &fromPartial, *pType, partial ).isRead(), partial.c_str() );
    SW_EXPECT_EQUAL( 0, fromPartial._arrScore[sw::TestTrailingCountEnum::Alpha] );
    SW_EXPECT_EQUAL( 900, fromPartial._arrScore[sw::TestTrailingCountEnum::Gamma] );
}

/**
 * @brief `PROPERTY( Required )` 열거자 표는 열거자마다 키가 적혀야 합니다. 키를 적고 값을 비우면 명시적 "없음"으로 통과하고 빈 값으로 읽힌다.
 * @details 쓰기는 빈 칸도 키를 쓰므로 XML · JSON 왕복 뒤에도 모든 키가 남는다. 키 하나를 지운 원문은 `Serialization.RequiredMissing` 으로 멈춘다.
 */
SW_TEST_CASE( ReflectionContainersTest, RequiredEnumArrayNeedsEveryKey )
{
    const sw::TypeInfo* pType = sw::RequiredEnumArraySubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );

    sw::RequiredEnumArraySubject source;
    source._arrName[sw::TestTrailingCountEnum::Alpha] = sw::hashed_string( "AlphaSound" );
    source._arrName[sw::TestTrailingCountEnum::Gamma] = sw::hashed_string( "GammaSound" ); // Beta 는 빈 값 = 소리 없음
    const auto isSame                                 = []( const sw::RequiredEnumArraySubject& subject )
    {
        return subject._arrName[sw::TestTrailingCountEnum::Alpha] == sw::hashed_string( "AlphaSound" ) && subject._arrName[sw::TestTrailingCountEnum::Beta].empty() &&
               subject._arrName[sw::TestTrailingCountEnum::Gamma] == sw::hashed_string( "GammaSound" );
    };

    const sw::string xml = sw::XMLSerializer::serialize( &source, *pType );
    SW_EXPECT_TRUE_MSG( xml.find( "key=\"Beta\"" ) != sw::string::npos, xml.c_str() ); // 빈 칸도 키를 쓴다
    sw::RequiredEnumArraySubject fromXML;
    fromXML._arrName[sw::TestTrailingCountEnum::Beta] = sw::hashed_string( "Stale" );
    SW_EXPECT_TRUE_MSG( sw::XMLSerializer::deserialize( &fromXML, *pType, xml ).isRead(), xml.c_str() );
    SW_EXPECT_TRUE_MSG( isSame( fromXML ), xml.c_str() );

    const sw::string json = sw::JSONSerializer::serialize( &source, *pType ).value();
    SW_EXPECT_TRUE_MSG( json.find( "\"Beta\"" ) != sw::string::npos, json.c_str() );
    sw::RequiredEnumArraySubject fromJSON;
    SW_EXPECT_TRUE_MSG( sw::JSONSerializer::deserialize( &fromJSON, *pType, json ).isRead(), json.c_str() );
    SW_EXPECT_TRUE_MSG( isSame( fromJSON ), json.c_str() );

    // 키를 지우면 값이 비어 읽히는 것과 같아도 오류다 — 판정은 원문이 키를 적었는지다.
    sw::string   xmlMissing = xml;
    const size_t betaBegin  = xmlMissing.find( "<entry key=\"Beta\"" );
    SW_REQUIRE_TRUE( betaBegin != sw::string::npos );
    const size_t nextEntry = xmlMissing.find( "<entry", betaBegin + 1 );
    SW_REQUIRE_TRUE( nextEntry != sw::string::npos );
    xmlMissing.erase( betaBegin, nextEntry - betaBegin );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    sw::RequiredEnumArraySubject fromMissingXML;
    SW_EXPECT_FALSE_MSG( sw::XMLSerializer::deserialize( &fromMissingXML, *pType, xmlMissing ).isRead(), xmlMissing.c_str() );

    sw::RequiredEnumArraySubject jsonSource              = source;
    jsonSource._arrName[sw::TestTrailingCountEnum::Beta] = sw::hashed_string( "BetaSound" );
    sw::string   jsonMissing                             = sw::JSONSerializer::serialize( &jsonSource, *pType ).value();
    const size_t betaMember                              = jsonMissing.find( "\"Beta\"" );
    SW_REQUIRE_TRUE( betaMember != sw::string::npos );
    const size_t gammaMember = jsonMissing.find( "\"Gamma\"", betaMember );
    SW_REQUIRE_TRUE( gammaMember != sw::string::npos );
    jsonMissing.erase( betaMember, gammaMember - betaMember ); // 멤버는 열거자 순서라 Beta 의 이름 · 값 · 쉼표가 Gamma 앞에서 끝난다
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    sw::RequiredEnumArraySubject fromMissingJSON;
    SW_EXPECT_FALSE_MSG( sw::JSONSerializer::deserialize( &fromMissingJSON, *pType, jsonMissing ).isRead(), jsonMissing.c_str() );
}

/**
 * @brief [ReflectionContainersTest] 파서가 `optional<T>` 칸을 원소 0 · 1 개인 시퀀스(`OptionalWrapper`)로 등록한다
 * @details 원소 형식은 별칭을 벗긴 T 이고, 시간 길이 원소는 칸의 `Units` 를 받는다.
 */
SW_TEST_CASE( ReflectionContainersTest, OptionalFieldIsRegisteredAsOptionalSequence )
{
    const sw::TypeInfo* pType = sw::OptionalFieldSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pDelay = pType->findProperty( "_delay" );
    SW_REQUIRE_NOT_NULL( pDelay );
    SW_REQUIRE_NOT_NULL( pDelay->_container._pWrapper );
    const sw::ISequenceContainerWrapper* pSequence = pDelay->_container._pWrapper->asSequence();
    SW_REQUIRE_NOT_NULL( pSequence );
    SW_EXPECT_TRUE( pSequence->isOptional() );
    SW_EXPECT_FALSE( pSequence->isFixedSize() );
    SW_EXPECT_TRUE( pDelay->_container._elementTypeName == sw::hashed_string( "Duration" ) );
    SW_EXPECT_TRUE( pDelay->getDurationKeyUnit() != 0 );
    SW_EXPECT_TRUE( sw::PropertySerializer::findOptional( *pDelay ) == pSequence );

    // 래퍼는 둘째 원소를 받지 않는다 — 마지막 값으로 덮어쓰면 "적은 값 둘" 이 조용히 하나가 된다.
    sw::OptionalFieldSubject subject;
    SW_EXPECT_EQUAL( size_t( 0 ), pSequence->getSize( &subject._delay ) );
    SW_EXPECT_TRUE( pSequence->appendElement( &subject._delay, 0, [&]( void* pElement ) -> bool
    {
        *static_cast<sw::Duration*>( pElement ) = sw::Duration::fromSeconds( 2 );
        return true;
    } ) );
    SW_EXPECT_FALSE( pSequence->appendElement( &subject._delay, 1, [&]( void* ) -> bool
    { return true; } ) );
    SW_EXPECT_TRUE( subject._delay == sw::Duration::fromSeconds( 2 ) );
    SW_EXPECT_TRUE( pSequence->removeAt( &subject._delay, 0 ) );
    SW_EXPECT_FALSE( subject._delay.has_value() );
}

/**
 * @brief [ReflectionContainersTest] optional 칸은 빈 값 · 0 · 값이 XML · JSON · 바이너리 · 스키마 속성(`XMLFields`)에서 서로 다르게 왕복한다
 * @details 글 형식은 원소를 칸의 값 하나로 쓰고 빈 값은 칸을 적지 않는다. 읽기는 없는 칸을 빈 값으로 받아 읽기 전 값이 남지 않는다.
 */
SW_TEST_CASE( ReflectionContainersTest, OptionalFieldRoundTripsEmptyZeroAndValue )
{
    const sw::TypeInfo* pType = sw::OptionalFieldSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );

    sw::OptionalFieldSubject arrListCase[3];
    arrListCase[1]._delay = sw::Duration::zero();
    arrListCase[2]._delay = sw::Duration::fromMilliseconds( 250 );
    arrListCase[2]._pick  = sw::TestTrailingCountEnum::Gamma;
    for ( sw::OptionalFieldSubject& subject : arrListCase )
    {
        subject._after = 42;
    }

    for ( const sw::OptionalFieldSubject& source : arrListCase )
    {
        const auto isSame = [&source]( const sw::OptionalFieldSubject& subject )
        { return subject._delay == source._delay && subject._pick == source._pick && subject._after == 42; };
        // 읽기 전 값을 채워 둔다 — 없는 칸이 빈 값으로 읽히지 않으면 이 값이 남는다.
        const auto makeDirty = []()
        {
            sw::OptionalFieldSubject dirty;
            dirty._delay = sw::Duration::fromSeconds( 9 );
            dirty._pick  = sw::TestTrailingCountEnum::Alpha;
            return dirty;
        };

        const sw::string xml = sw::XMLSerializer::serialize( &source, *pType );
        SW_EXPECT_TRUE_MSG( source._delay.has_value() == ( xml.find( "_delay" ) != sw::string::npos ), xml.c_str() ); // 빈 값은 속성을 쓰지 않는다
        sw::OptionalFieldSubject fromXML = makeDirty();
        SW_EXPECT_TRUE_MSG( sw::XMLSerializer::deserialize( &fromXML, *pType, xml ).isRead(), xml.c_str() );
        SW_EXPECT_TRUE_MSG( isSame( fromXML ), xml.c_str() );

        const sw::string json = sw::JSONSerializer::serialize( &source, *pType ).value();
        SW_EXPECT_TRUE_MSG( source._delay.has_value() == ( json.find( "_delay" ) != sw::string::npos ), json.c_str() );
        sw::OptionalFieldSubject fromJSON = makeDirty();
        SW_EXPECT_TRUE_MSG( sw::JSONSerializer::deserialize( &fromJSON, *pType, json ).isRead(), json.c_str() );
        SW_EXPECT_TRUE_MSG( isSame( fromJSON ), json.c_str() );

        sw::vector<uint8> bytes;
        SW_EXPECT_TRUE( sw::BinarySerializer::serialize( &source, *pType, bytes ) );
        sw::OptionalFieldSubject fromBinary = makeDirty();
        SW_EXPECT_TRUE( sw::BinarySerializer::deserialize( &fromBinary, *pType, bytes.data(), bytes.size() ).isRead() );
        SW_EXPECT_TRUE( isSame( fromBinary ) );

        // 스키마 속성은 기본값(빈 값)을 생략하고, 적은 0 은 쓴다.
        sw::XMLDocument   document;
        const sw::XMLNode root = document.appendRoot( "Row" );
        sw::XMLFields::writeProperties( root, source );
        const utf8* const pDelayText = root.findAttribute( "delay" );
        SW_EXPECT_TRUE( source._delay.has_value() == ( pDelayText != nullptr ) );
        if ( source._delay == sw::Duration::zero() && pDelayText != nullptr )
            SW_EXPECT_EQUAL( sw::string( "0" ), sw::string( pDelayText ) );
        sw::ValidationContext context( "OptionalFieldSubject" );
        const auto [fromParams, bParamsRead] = sw::XMLFields::readProperties<sw::OptionalFieldSubject>( root, context );
        SW_REQUIRE_TRUE( bParamsRead );
        SW_EXPECT_TRUE( isSame( fromParams ) );
    }

    // 범위(Min = 0)는 적은 원소에 걸린다.
    sw::XMLDocument   negative;
    const sw::XMLNode negativeRoot = negative.appendRoot( "Row" );
    negativeRoot.setAttribute( "delay", "-1" );
    sw::ValidationContext negativeContext( "OptionalFieldSubject" );
    SW_EXPECT_FALSE( sw::XMLFields::readProperties<sw::OptionalFieldSubject>( negativeRoot, negativeContext )._bValid );
}

/**
 * @brief [ReflectionContainersTest] 스키마 속성 읽기는 적지 않은 칸을 형식의 기본값으로 되돌리고, 덮어쓰기 읽기만 지금 값을 둔다
 * @details 같은 값에 다시 읽는 곳(`*this` 에 읽는 설정 · 다시 읽기)에 옛 값이 남으면 파일에서 지운 칸이 계속 살아 있다.
 *          손 읽기 속성은 부르는 쪽 몫이라 두 읽기 모두 건드리지 않는다.
 */
SW_TEST_CASE( ReflectionContainersTest, SchemaReadRestoresUnwrittenValuesAndOverlayKeepsThem )
{
    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Row" );
    root.setAttribute( "pick", "Beta" );

    const auto makeDirty = []()
    {
        sw::OptionalFieldSubject dirty;
        dirty._delay = sw::Duration::fromSeconds( 9 );
        dirty._pick  = sw::TestTrailingCountEnum::Alpha;
        dirty._after = 7;
        return dirty;
    };

    sw::ValidationContext          context( "Row" );
    const sw::OptionalFieldSubject defaults{};
    const sw::TypeInfo&            typeInfo = *sw::OptionalFieldSubject::StaticType();
    // 타입 지정 판은 새 값에만 읽으므로 옛 값 위의 되돌리기는 기본값을 직접 넘기는 판으로 본다.
    sw::OptionalFieldSubject reread = makeDirty();
    SW_REQUIRE_TRUE( sw::XMLFields::readProperties( root, &reread, &defaults, typeInfo, context ) );
    SW_EXPECT_TRUE( reread._pick == sw::TestTrailingCountEnum::Beta );
    SW_EXPECT_FALSE( reread._delay.has_value() );
    SW_EXPECT_EQUAL( 0, reread._after );

    auto [fresh, bFreshRead] = sw::XMLFields::readProperties<sw::OptionalFieldSubject>( root, context );
    SW_REQUIRE_TRUE( bFreshRead );
    SW_EXPECT_TRUE( fresh._pick == sw::TestTrailingCountEnum::Beta );
    SW_EXPECT_FALSE( fresh._delay.has_value() );
    SW_EXPECT_EQUAL( 0, fresh._after );

    sw::OptionalFieldSubject overlay = makeDirty();
    SW_REQUIRE_TRUE( sw::XMLFields::overlayProperties( root, overlay, context ) );
    SW_EXPECT_TRUE( overlay._pick == sw::TestTrailingCountEnum::Beta );
    SW_EXPECT_TRUE( overlay._delay == sw::Duration::fromSeconds( 9 ) );
    SW_EXPECT_EQUAL( 7, overlay._after );
}

/**
 * @brief [ReflectionContainersTest] 공용 머리(`XMLFields::isCommonHeaderName` — 판 · 부모 · id · type)는 어느 형식의 칸이 아니어도 받고, 그 밖의 모르는 이름은 오류다
 * @details 주인이 손으로 읽는 칸을 이름만 선언하는 지정자는 없다 — 선언하지 않은 이름은 오타로 본다.
 */
SW_TEST_CASE( ReflectionContainersTest, CommonHeaderNamesAreAcceptedAndOtherNamesAreNot )
{
    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Row" );
    root.setAttribute( "count", "3" );
    root.setAttribute( "formatVersion", "0" );
    sw::ValidationContext context( "Row" );
    const auto [read, bRead] = sw::XMLFields::readProperties<sw::SingleCountSubject>( root, context );
    SW_REQUIRE_TRUE_MSG( bRead, context.joinMessages().c_str() );
    SW_EXPECT_EQUAL( 3, read._count );

    root.setAttribute( "layout", "grid 3x2" );
    sw::ValidationContext unknownContext( "Row" );
    SW_EXPECT_FALSE( sw::XMLFields::readProperties<sw::SingleCountSubject>( root, unknownContext )._bValid );
    SW_EXPECT_EQUAL( 1u, sw::ValidationContextTestAccess::countWithLogID( unknownContext, "XMLFields.UnknownField" ) );
}

/**
 * @brief [ReflectionContainersTest] 속성 하나에 적는 목록이 벡터 원소 · 고정 배열 · 목록 하나뿐인 구조체를 읽고, 칸이 둘 이상인 구조체의 목록은 표시 없이 자식 원소다
 * @details 결함이면 데이터마다 손 파서가 다시 생긴다. 틀린 글(성분이나 칸 수가 안 맞음 · 범위 밖 · 속성으로 적은 구조체 목록)은 기본값으로 메우지 않고 오류다.
 */
SW_TEST_CASE( ReflectionContainersTest, AttributeTextListReadsStructsVectorsAndFixedArrays )
{
    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Row" );
    const sw::XMLNode units    = root.appendChild( "units" );
    const sw::XMLNode knight = units.appendChild( "item" );
    knight.setAttribute( "id", "knight" );
    knight.setAttribute( "count", "3" );
    units.appendChild( "item" ).setAttribute( "id", "archer" );
    root.setAttribute( "points", "0,1; 2 3" );
    root.setAttribute( "slots", "4 5 6" );
    root.setAttribute( "names", "red, blue" );
    root.setAttribute( "waits", "1.5 2" );
    sw::ValidationContext context( "Row" );
    const auto [read, bRead] = sw::XMLFields::readProperties<sw::TextListSubject>( root, context );
    SW_REQUIRE_TRUE( bRead );
    SW_REQUIRE_EQUAL( size_t( 2 ), read._listUnit.size() );
    SW_EXPECT_TRUE( read._listUnit[0]._id == sw::hashed_string( "knight" ) && read._listUnit[0]._count == 3 );
    SW_EXPECT_TRUE( read._listUnit[1]._id == sw::hashed_string( "archer" ) && read._listUnit[1]._count == 1 );
    SW_REQUIRE_EQUAL( size_t( 2 ), read._listPoint.size() );
    SW_EXPECT_NEAR( 2.0f, read._listPoint[1]._x, 1e-6f );
    SW_EXPECT_NEAR( 3.0f, read._listPoint[1]._y, 1e-6f );
    SW_EXPECT_TRUE( read._arrSlot[0] == 4 && read._arrSlot[1] == 5 && read._arrSlot[2] == 6 );
    SW_REQUIRE_EQUAL( size_t( 2 ), read._names._listName.size() );
    SW_EXPECT_TRUE( read._names._listName[1] == sw::hashed_string( "blue" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), read._listWait.size() );
    SW_EXPECT_TRUE( read._listWait[0] == sw::Duration::fromMilliseconds( 1500 ) );

    struct BadCase
    {
        const utf8* _pName;
        const utf8* _pText;
    };
    static constexpr BadCase kArrBad[] = {
        {  "units",   "archer:3" },
        { "points",      "0,1 2" },
        { "points", "0; 1 2 3" },
        {  "slots",        "4 5" },
        {  "slots",    "4 5 6 7" },
        {  "slots",     "4 5 -6" },
    };
    for ( const BadCase& bad : kArrBad )
    {
        sw::XMLDocument   badDocument;
        const sw::XMLNode badRoot = badDocument.appendRoot( "Row" );
        badRoot.setAttribute( bad._pName, bad._pText );
        sw::ValidationContext badContext( "Row" );
        SW_EXPECT_FALSE_MSG( sw::XMLFields::readProperties<sw::TextListSubject>( badRoot, badContext )._bValid, bad._pText );
    }
}

/**
 * @brief [ReflectionContainersTest] 선언하지 않은 이름의 속성은 `ExtraAttributeList` 가 적은 차례대로 받는다
 * @details 선언한 칸이 먼저다. 못 읽은 값은 오류이고 목록에 남지 않으며, 다른 스키마가 맡은 이름은 들지 않는다.
 */
SW_TEST_CASE( ReflectionContainersTest, ExtraAttributesCollectUndeclaredNames )
{
    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Row" );
    root.setAttribute( "wood", "2" );
    root.setAttribute( "limit", "7" );
    root.setAttribute( "stone", "many" );
    root.setAttribute( "type", "4" );
    root.setAttribute( "other", "text" );
    const auto            claimsOther = []( const utf8* pName ) { return sw::XMLNode::isSameName( pName, "other" ); };
    sw::ValidationContext context( "Row" );
    const auto [read, bRead] = sw::XMLFields::readProperties<sw::ExtraAttributesSubject>( root, context, +claimsOther );
    SW_EXPECT_FALSE( bRead );
    SW_EXPECT_EQUAL( 1u, sw::ValidationContextTestAccess::countWithLogID( context, "XMLFields.ValueUnreadable" ) );
    SW_EXPECT_EQUAL( 7, read._limit );
    SW_REQUIRE_EQUAL( size_t( 2 ), read._listEntry.size() );
    SW_EXPECT_TRUE( read._listEntry[0]._id == sw::hashed_string( "wood" ) && read._listEntry[0]._count == 2 );
    SW_EXPECT_TRUE( read._listEntry[1]._id == sw::hashed_string( "type" ) && read._listEntry[1]._count == 4 );

    // 쓰기는 원소마다 제 이름의 속성이다. 결함이면 열린 이름을 읽은 형식이 저장에서 그 값을 말없이 잃는다.
    sw::XMLDocument   written;
    const sw::XMLNode writtenRoot = written.appendRoot( "Row" );
    sw::XMLFields::writeProperties( writtenRoot, read );
    SW_EXPECT_TRUE( writtenRoot.getAttributeText( "limit" ) == "7" );
    SW_EXPECT_TRUE( writtenRoot.getAttributeText( "wood" ) == "2" );
    SW_EXPECT_TRUE( writtenRoot.getAttributeText( "type" ) == "4" );
    SW_EXPECT_FALSE( writtenRoot.hasAttribute( "stone" ) );
}

/**
 * @brief [ReflectionContainersTest] 다른 읽기가 맡는 이름의 술어(`AcceptAttributeFunction`)가 형식의 칸 이름을 덮지 않는다
 * @details 결함이면 술어가 같은 이름을 답하는 칸(일정 조건의 `chance` 와 생물 종의 `_chance`)이 조용히 기본값으로 남는다.
 */
SW_TEST_CASE( ReflectionContainersTest, FieldNameWinsOverOtherReaderPredicate )
{
    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Row" );
    root.setAttribute( "count", "5" );
    root.setAttribute( "weathers", "sunny" );
    const auto claimsCountAndWeathers = []( const utf8* pName ) { return sw::XMLNode::isSameName( pName, "count" ) || sw::XMLNode::isSameName( pName, "weathers" ); };
    sw::ValidationContext context( "Row" );
    auto [read, bRead] = sw::XMLFields::readProperties<sw::SingleCountSubject>( root, context, +claimsCountAndWeathers );
    SW_EXPECT_TRUE( bRead );
    SW_EXPECT_EQUAL( 5, read._count );

    sw::JSONDocument json;
    SW_REQUIRE_TRUE( json.parse( R"({ "count": 6, "weathers": "sunny" })" ) );
    const sw::PropertyReadResult<sw::SingleCountSubject> jsonRead = sw::JSONFields::readProperties<sw::SingleCountSubject>( json.getRoot(), "Row", +claimsCountAndWeathers );
    SW_EXPECT_TRUE( jsonRead._bValid );
    SW_EXPECT_EQUAL( 6, jsonRead._value._count );
}

/**
 * @brief [ReflectionContainersTest] 자식 원소는 자식 원소 칸(`ChildElement` · `XMLForm = Repeated`)의 이름만 받는다. 자식 원소 칸이 없는 형식도 같다
 * @details 결함이면 철자가 틀린 자식 원소나 자식으로 적은 속성 칸이 읽히지 않은 채 지나가 그 내용이 조용히 빠진다. 자식을 이어 읽는 호출만 `pfnOtherChild` 로 밝힌다.
 */
SW_TEST_CASE( ReflectionContainersTest, FieldChildrenAcceptOnlyDeclaredNames )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    sw::XMLDocument               document;
    const sw::XMLNode             root = document.appendRoot( "Row" );
    const sw::ElementFieldSubject subject{};
    SW_EXPECT_FALSE( sw::XMLFields::findFieldChild( root, subject, subject._source ).isValid() );
    const sw::XMLNode source = sw::XMLFields::appendFieldChild( root, subject, subject._source );
    SW_EXPECT_TRUE( source.isNamed( "source" ) );
    SW_EXPECT_TRUE( sw::XMLFields::findFieldChild( root, subject, subject._source ).isValid() );
    SW_EXPECT_TRUE( sw::XMLFields::isFieldName<sw::ElementFieldSubject>( "source" ) );
    SW_EXPECT_FALSE( sw::XMLFields::isFieldName<sw::ElementFieldSubject>( "suorce" ) );

    const auto readsWithoutUnknownChild = []( const utf8* pText, sw::XMLFields::AcceptAttributeFunction pfnOtherChild )
    {
        sw::XMLDocument parsed;
        SW_EXPECT_TRUE( parsed.parse( pText ) );
        sw::ValidationContext context( "Row" );
        const auto [read, bRead] = sw::XMLFields::readProperties<sw::ElementFieldSubject>( parsed.getRoot(), context, nullptr, pfnOtherChild );
        return bRead && context.report();
    };
    // `limit` 은 속성 칸이라 자식 원소로 적으면 아무도 읽지 않는다.
    SW_EXPECT_FALSE( readsWithoutUnknownChild( R"(<Row><limit/></Row>)", nullptr ) );
    SW_EXPECT_FALSE( readsWithoutUnknownChild( R"(<Row><suorce/></Row>)", nullptr ) );
    SW_EXPECT_TRUE( readsWithoutUnknownChild( R"(<Row><suorce/></Row>)", &sw::XMLFields::isChildReadByCaller ) );

    // 자식 원소 칸이 하나도 없는 형식(잎 원소) 아래의 원소도 같다.
    sw::XMLDocument leaf;
    SW_REQUIRE_TRUE( leaf.parse( R"(<Row count="5"><Note/></Row>)" ) );
    sw::ValidationContext leafContext( "Row" );
    SW_EXPECT_FALSE( sw::XMLFields::readProperties<sw::SingleCountSubject>( leaf.getRoot(), leafContext )._bValid );
    (void)leafContext.report();
    sw::ValidationContext callerContext( "Row" );
    SW_EXPECT_TRUE( sw::XMLFields::readProperties<sw::SingleCountSubject>( leaf.getRoot(), callerContext, nullptr, &sw::XMLFields::isChildReadByCaller )._bValid );
}

/**
 * @brief [ReflectionContainersTest] 되풀이 목록에서 원소 형식의 열쇠(`InheritKey`)가 겹치면 읽기 오류다
 * @details 결함이면 두 줄이 다 실려 id 조회가 첫 줄만 본다 — 복사해 고친 둘째 줄이 말없이 죽는다. 이름은 대소문자를 가리지 않고, 비운 열쇠는 겹침이 아니다.
 */
SW_TEST_CASE( ReflectionContainersTest, RepeatedRowsRejectTheSameKey )
{
    SW_EXPECT_LOG( "XMLFields.RepeatedKey" );
    const auto countErrors = []( const utf8* pText )
    {
        sw::XMLDocument document;
        SW_EXPECT_TRUE( document.parse( pText ) );
        sw::ValidationContext context( "Row" );
        const auto [read, bRead] = sw::XMLFields::readProperties<sw::KeyedRowsSubject>( document.getRoot(), context );
        SW_EXPECT_EQUAL( context.getErrorCount() == 0, bRead );
        (void)context.report();
        return context.getErrorCount();
    };
    SW_EXPECT_EQUAL( 0, countErrors( R"(<Row><Step id="a"/><Step id="b"/><Step/><Step/></Row>)" ) );
    SW_EXPECT_EQUAL( 1, countErrors( R"(<Row><Step id="a"/><Step id="b"/><Step id="A"/></Row>)" ) );
}

/**
 * @brief [ReflectionContainersTest] 자식 원소 칸(`ChildElement` · `ItemElement` · `XMLForm = Repeated`)은 구조체 · 선택 구조체 · 감싼 목록 · 글 줄 · 되풀이하는 원소를 읽고, 쓴 글을 다시 읽으면 같다
 * @details 빈 단일 원소(`<target/>`)는 안 적은 것이다 — 부모와의 차이 파일이 물려받은 원소를 그렇게 비운다. 결함이면 원소마다 손 파서가 다시 생긴다.
 */
SW_TEST_CASE( ReflectionContainersTest, ChildElementsRoundTrip )
{
    const auto expectSample = []( const sw::ElementFieldSubject& read )
    {
        SW_EXPECT_EQUAL( 3, read._limit );
        SW_EXPECT_TRUE( read._source._name == sw::hashed_string( "hips" ) && read._source._count == 1 );
        SW_EXPECT_FALSE( read._target.has_value() );
        SW_REQUIRE_EQUAL( size_t( 2 ), read._listNode.size() );
        SW_EXPECT_TRUE( read._listNode[0]._name == sw::hashed_string( "a" ) && read._listNode[0]._count == 2 );
        SW_REQUIRE_EQUAL( size_t( 2 ), read._listNode[1]._listTag.size() );
        SW_EXPECT_TRUE( read._listNode[1]._listTag[1] == sw::hashed_string( "blue" ) );
        SW_REQUIRE_EQUAL( size_t( 1 ), read._listFrame.size() );
        SW_REQUIRE_EQUAL( size_t( 2 ), read._listFrame[0]._listWeight.size() );
        SW_EXPECT_NEAR( 0.25f, read._listFrame[0]._listWeight[1], 1e-6f );
        SW_REQUIRE_EQUAL( size_t( 2 ), read._listClip.size() );
        SW_EXPECT_TRUE( read._listClip[1]._name == sw::hashed_string( "run" ) );
        SW_REQUIRE_EQUAL( size_t( 2 ), read._inputs._listRow.size() ); // 감싼 원소 없이 칸 이름이 되풀이한다
        SW_EXPECT_TRUE( read._inputs._listRow[1]._name == sw::hashed_string( "salt" ) );
        SW_REQUIRE_EQUAL( size_t( 1 ), read._plan._listStep.size() );
    };
    sw::XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Row limit="3"><source name="hips"/><target/>
        <nodes><node name="a" count="2"/><node name="b"><tags><item>red</item><item>blue</item></tags></node></nodes>
        <frames><Frame>0.5,0.25</Frame></frames><clip name="walk"/><clip name="run"/>
        <in name="egg"/><in name="salt" count="2"/><plan><step name="mix"/></plan></Row>)" ) );
    sw::ValidationContext context( "Row" );
    const auto [read, bRead] = sw::XMLFields::readProperties<sw::ElementFieldSubject>( document.getRoot(), context );
    SW_REQUIRE_TRUE_MSG( bRead, context.joinMessages().c_str() );
    expectSample( read );

    sw::XMLDocument   written;
    const sw::XMLNode writtenRoot = written.appendRoot( "Row" );
    sw::XMLFields::writeProperties( writtenRoot, read );
    SW_EXPECT_FALSE( writtenRoot.findChild( "target" ).isValid() );
    const auto [reread, bReread] = sw::XMLFields::readProperties<sw::ElementFieldSubject>( writtenRoot, context );
    SW_REQUIRE_TRUE_MSG( bReread, written.saveToString().c_str() );
    expectSample( reread );
}

/**
 * @brief [ReflectionContainersTest] 자식 원소 칸은 모르는 자식 · 두 번 적은 감싼 원소 · 모르는 줄 · 빈 이름 줄 · 줄의 필수 칸 누락 · 속성으로 적은 자식 칸을 오류로 알린다
 */
SW_TEST_CASE( ReflectionContainersTest, ChildElementsRejectUnknownAndRepeated )
{
    struct BadCase
    {
        const utf8* _pXML;
        const utf8* _pLogID;
    };
    static constexpr BadCase kArrBad[] = {
        {                                          R"(<Row><nodse/></Row>)",               "Xml.UnknownElement" },
        {                                 R"(<Row><nodes/><nodes/></Row>)",              "Xml.RepeatedElement" },
        {                R"(<Row><nodes><item name="a"/></nodes></Row>)",               "Xml.UnknownElement" },
        {                  R"(<Row><nodes><node count="2"/></nodes></Row>)", "XMLFields.RequiredFieldMissing" },
        { R"(<Row><clip name="a"><tags><item>none</item></tags></clip></Row>)",     "XMLFields.ValueUnreadable" },
        {                R"(<Row><source name="a"><extra/></source></Row>)",               "Xml.UnknownElement" },
        {                                       R"(<Row nodes="a"></Row>)",         "XMLFields.UnknownField" },
        {           R"(<Row><source name="a" count="-1"/></Row>)",      "XMLFields.ValueOutOfRange" },
        {                                 R"(<Row><level>11</level></Row>)",      "XMLFields.ValueOutOfRange" }, // 글로 적은 값도 범위를 본다
        {                                R"(<Row><in count="2"/></Row>)", "XMLFields.RequiredFieldMissing" },
        {               R"(<Row><in name="a"><step name="b"/></in></Row>)",               "Xml.UnknownElement" },
        {                       R"(<Row><source name="a">extra</source></Row>)",      "XMLFields.ValueUnreadable" }, // 읽는 칸이 없는 글
    };
    for ( const BadCase& bad : kArrBad )
    {
        sw::XMLDocument document;
        SW_REQUIRE_TRUE( document.parse( bad._pXML ) );
        sw::ValidationContext context( "Row" );
        SW_EXPECT_FALSE_MSG( sw::XMLFields::readProperties<sw::ElementFieldSubject>( document.getRoot(), context )._bValid, bad._pXML );
        SW_EXPECT_TRUE_MSG( sw::ValidationContextTestAccess::countWithLogID( context, bad._pLogID ) == 1u, bad._pXML );
    }
}

/** @brief [ReflectionContainersTest] `NonEmpty` 목록은 필수다 — 안 적은 것과 빈 원소가 저마다의 오류이고, 줄이 있으면 읽힌다 */
SW_TEST_CASE( ReflectionContainersTest, NonEmptyElementListMustBeWrittenWithRows )
{
    struct Case
    {
        const utf8* _pXML;
        const utf8* _pLogID; ///< nullptr 이면 읽혀야 한다
    };
    static constexpr Case kArrCase[] = {
        {                                  R"(<Row></Row>)", "XMLFields.RequiredFieldMissing" },
        {                          R"(<Row><marks/></Row>)",            "XMLFields.EmptyList" },
        { R"(<Row><marks><item>a</item></marks></Row>)",                              nullptr },
    };
    for ( const Case& testCase : kArrCase )
    {
        sw::XMLDocument document;
        SW_REQUIRE_TRUE( document.parse( testCase._pXML ) );
        sw::ValidationContext context( "Row" );
        const bool            bRead = sw::XMLFields::readProperties<sw::ElementNonEmptySubject>( document.getRoot(), context )._bValid;
        SW_EXPECT_TRUE_MSG( bRead == ( testCase._pLogID == nullptr ), testCase._pXML );
        SW_EXPECT_TRUE_MSG( bRead || sw::ValidationContextTestAccess::countWithLogID( context, testCase._pLogID ) == 1u, testCase._pXML );
    }
}

/**
 * @brief [ReflectionContainersTest] 적힌 칸 표(`PropertyWrittenSet`)는 파일이 적은 속성 칸 · 자식 원소 칸만 적혔다고 답한다
 * @details 결함이면 적었는지가 뜻인 판정(숫자 설정의 범위 · 가상 커서)이 원소를 다시 엿보는 손 읽기로 돌아간다.
 */
SW_TEST_CASE( ReflectionContainersTest, WrittenSetTellsWhichPropertiesTheFileWrote )
{
    sw::XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Row limit="1"><source name="hips"/><clip name="walk"/></Row>)" ) );
    sw::ValidationContext   context( "Row" );
    sw::PropertyWrittenSet  written;
    const auto [read, bRead] = sw::XMLFields::readProperties<sw::ElementFieldSubject>( document.getRoot(), context, written );
    SW_REQUIRE_TRUE_MSG( bRead, context.joinMessages().c_str() );
    SW_EXPECT_TRUE( written.isWritten( read, read._limit ) ); // 기본값과 같은 값을 적어도 적은 것이다
    SW_EXPECT_TRUE( written.isWritten( read, read._source ) );
    SW_EXPECT_TRUE( written.isWritten( read, read._listClip ) );
    SW_EXPECT_FALSE( written.isWritten( read, read._target ) );
    SW_EXPECT_FALSE( written.isWritten( read, read._listNode ) );
}

/**
 * @brief [ReflectionContainersTest] 값 글 읽기(`readValueText`)는 칸 읽기와 같은 글 코덱으로 수 · 불리언 · 세 수 · 이름을 읽고, 틀린 글은 값을 그대로 둔다
 * @details 결함이면 종류를 등록 표가 정하는 인자(알림 처리기 인자)가 속성 손 읽기로 돌아간다.
 */
SW_TEST_CASE( ReflectionContainersTest, ValueTextReadsBuiltinsAndKeepsTheValueOnFailure )
{
    float number = 1.0f;
    SW_EXPECT_TRUE( sw::XMLFields::readValueText( " 2.5 ", number ) );
    SW_EXPECT_NEAR( 2.5f, number, 1e-6f );
    SW_EXPECT_FALSE( sw::XMLFields::readValueText( "fast", number ) );
    SW_EXPECT_NEAR( 2.5f, number, 1e-6f );
    bool bFlag = false;
    SW_EXPECT_TRUE( sw::XMLFields::readValueText( "true", bFlag ) && bFlag );
    sw::float3 vector{};
    SW_EXPECT_TRUE( sw::XMLFields::readValueText( "0 0.1 2", vector ) && sw::XMLFields::readValueText( "0,0.1,2", vector ) );
    SW_EXPECT_NEAR( 0.1f, vector._y, 1e-6f );
    SW_EXPECT_FALSE( sw::XMLFields::readValueText( "0 1", vector ) );
    sw::hashed_string name( "old" );
    SW_EXPECT_TRUE( sw::XMLFields::readValueText( "hips", name ) && name == sw::hashed_string( "hips" ) );
    SW_EXPECT_FALSE( sw::XMLFields::readValueText( "none", name ) );
    SW_EXPECT_FALSE( sw::XMLFields::readValueText( "", name ) );
    SW_EXPECT_TRUE( name == sw::hashed_string( "hips" ) );
}

/**
 * @brief [ReflectionContainersTest] 자식 원소 없이 쓰기(`writeEveryAttribute`)는 속성 칸만 쓰고, 그렇게 쓴 원소에 자식을 따로 더한 글도 칸 읽기로 읽힌다
 */
SW_TEST_CASE( ReflectionContainersTest, WriteEveryAttributeLeavesChildElementsToTheOwner )
{
    sw::ElementFieldSubject subject;
    subject._limit        = 4;
    subject._source._name = sw::hashed_string( "hips" );
    subject._listClip.push_back( sw::ElementRowSubject{} );
    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Row" );
    sw::XMLFields::writeEveryAttribute( root, subject );
    SW_EXPECT_FALSE( root.findChild().isValid() );
    const sw::XMLNode source = sw::XMLFields::appendFieldChild( root, subject, subject._source );
    sw::XMLFields::writeEveryField( source, subject._source );
    sw::ValidationContext context( "Row" );
    const auto [read, bRead] = sw::XMLFields::readProperties<sw::ElementFieldSubject>( root, context );
    SW_REQUIRE_TRUE_MSG( bRead, document.saveToString().c_str() );
    SW_EXPECT_EQUAL( 4, read._limit );
    SW_EXPECT_TRUE( read._source._name == sw::hashed_string( "hips" ) );
    SW_EXPECT_TRUE( read._listClip.empty() );
}

/**
 * @brief [ReflectionContainersTest] 본문 칸(`PROPERTY( XMLForm = Text )`)은 원소의 글을 읽고 쓴다. 빈 본문은 적지 않은 것이고, 본문 칸 이름의 속성은 모르는 이름이다
 * @details 결함이면 속성과 본문을 함께 가진 원소(타일맵 셀 · 데이터 레이어)가 본문만 손 읽기로 돌아간다.
 */
SW_TEST_CASE( ReflectionContainersTest, ElementTextReadsAndWritesTheBody )
{
    sw::XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( "<Row name=\"cost\">\n\t1 2\n\t-3\n</Row>" ) );
    sw::ValidationContext  context( "Row" );
    sw::PropertyWrittenSet written;
    const auto [read, bRead] = sw::XMLFields::readProperties<sw::ElementTextSubject>( document.getRoot(), context, written );
    SW_REQUIRE_TRUE_MSG( bRead, context.joinMessages().c_str() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, read._listValue.size() );
    SW_EXPECT_EQUAL( -3, read._listValue[2] );
    SW_EXPECT_TRUE( written.isWritten( read, read._listValue ) );

    // 쓴 글을 다시 읽으면 같다. 빈 목록은 본문을 쓰지 않는다.
    sw::XMLDocument   writtenDocument;
    const sw::XMLNode root = writtenDocument.appendRoot( "Row" );
    sw::XMLFields::writeProperties( root, read );
    sw::ValidationContext rereadContext( "Row" );
    const auto [reread, bReread] = sw::XMLFields::readProperties<sw::ElementTextSubject>( root, rereadContext );
    SW_REQUIRE_TRUE_MSG( bReread, writtenDocument.saveToString().c_str() );
    SW_EXPECT_TRUE( reread._name == sw::hashed_string( "cost" ) && reread._listValue == read._listValue );
    sw::XMLDocument   emptyDocument;
    const sw::XMLNode emptyRoot = emptyDocument.appendRoot( "Row" );
    sw::XMLFields::writeProperties( emptyRoot, sw::ElementTextSubject{} );
    SW_EXPECT_TRUE( sw::string_view( emptyRoot.getText() ).empty() );

    /** @brief 틀린 원소 하나와 그 읽기가 남길 오류 id 입니다. */
    struct BadRow
    {
        const utf8* _pXML;
        const utf8* _pLogID;
    };
    const BadRow arrBadRow[] = {
        {           "<Row>1 x</Row>", "XMLFields.ValueUnreadable" }, // 숫자가 아닌 낱말
        { "<Row listValue=\"1 2\"/>",    "XMLFields.UnknownField" }, // 본문 칸은 속성으로 적지 않는다
    };
    for ( const BadRow& bad : arrBadRow )
    {
        sw::XMLDocument badDocument;
        SW_REQUIRE_TRUE( badDocument.parse( bad._pXML ) );
        sw::ValidationContext badContext( "Row" );
        SW_EXPECT_FALSE_MSG( sw::XMLFields::readProperties<sw::ElementTextSubject>( badDocument.getRoot(), badContext )._bValid, bad._pXML );
        SW_EXPECT_EQUAL( 1u, sw::ValidationContextTestAccess::countWithLogID( badContext, bad._pLogID ) );
    }

    // 필수 본문 칸의 빈 본문은 빠진 칸이다.
    sw::XMLDocument blankDocument;
    SW_REQUIRE_TRUE( blankDocument.parse( "<Row>  </Row>" ) );
    sw::ValidationContext blankContext( "Row" );
    SW_EXPECT_FALSE( sw::XMLFields::readProperties<sw::RequiredElementTextSubject>( blankDocument.getRoot(), blankContext )._bValid );
    SW_EXPECT_EQUAL( 1u, sw::ValidationContextTestAccess::countWithLogID( blankContext, "XMLFields.RequiredFieldMissing" ) );
}

/**
 * @brief [ReflectionContainersTest] 종류 키가 형식을 고르는 줄은 머리 칸과 열린 이름 목록으로 읽고, 열린 이름을 고른 구조체로 다시 읽는다. 품은 줄 목록은 배열 글로 와 같은 입구로 읽힌다
 * @details JSON 의 열린 이름은 글 · 수 · 불리언은 그 글, 배열 · 객체는 한 줄 JSON 글이다. 결함이면 부하 시나리오 단계처럼 종류마다 칸이 다른 목록이 손 읽기로 돌아간다.
 */
SW_TEST_CASE( ReflectionContainersTest, TypeKeyedRowReadsItsOpenNamesAsAStruct )
{
    const auto [row, bRowRead] = sw::JSONFields::readText<sw::TypeKeyedRowSubject>( R"({ "type": "bone", "name": "hips", "count": 5, "rows": [ { "type": "leaf", "name": "toe" }, { "type": "leaf" } ] })", "Row" );
    SW_REQUIRE_TRUE( bRowRead );
    SW_EXPECT_TRUE( row._type == "bone" );
    SW_REQUIRE_EQUAL( size_t{ 3 }, row._listArgument.size() );
    SW_EXPECT_TRUE( row._listArgument[0]._name == "name" && row._listArgument[0]._value == "hips" );
    SW_EXPECT_TRUE( row._listArgument[1]._name == "count" && row._listArgument[1]._value == "5" );
    SW_EXPECT_TRUE( row._listArgument[2]._name == "rows" );

    // 품은 줄 목록은 배열 글이다 — 같은 줄 형식으로 다시 읽는다.
    sw::vector<sw::TypeKeyedRowSubject> listChild;
    SW_REQUIRE_TRUE( sw::JSONFields::readListText( row._listArgument[2]._value, "Row.rows", listChild ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listChild.size() );
    SW_EXPECT_TRUE( listChild[0]._type == "leaf" && listChild[0]._listArgument.size() == 1 && listChild[1]._listArgument.empty() );

    // 나머지 열린 이름은 종류가 고른 구조체의 칸이다 — 필수 · 범위 · 모르는 이름은 속성 읽기와 같은 오류다.
    sw::vector<sw::NamedText> listText;
    listText.push_back( row._listArgument[0] );
    listText.push_back( row._listArgument[1] );
    sw::ValidationContext context( "Row" );
    const auto [params, bParamsRead] = sw::XMLFields::readNamedValues<sw::ElementRowSubject>( "bone", listText, context );
    SW_REQUIRE_TRUE_MSG( bParamsRead, context.joinMessages().c_str() );
    SW_EXPECT_TRUE( params._name == sw::hashed_string( "hips" ) && params._count == 5 );

    sw::ValidationContext unknownContext( "Row" );
    SW_EXPECT_FALSE( sw::XMLFields::readNamedValues<sw::ElementRowSubject>( "bone", row._listArgument, unknownContext )._bValid );
    SW_EXPECT_EQUAL( 1u, sw::ValidationContextTestAccess::countWithLogID( unknownContext, "XMLFields.UnknownField" ) );

    SW_EXPECT_LOG( "JSONFields.ExpectedArray" );
    SW_EXPECT_FALSE( sw::JSONFields::readListText( R"({ "type": "leaf" })", "Row.rows", listChild ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, listChild.size() );
}

/**
 * @brief [ReflectionContainersTest] 원문 칸(`RawJSONText`)은 JSON 값을 적힌 형식 그대로 받고 그 값으로 다시 쓴다 — 글의 따옴표 · 불리언 · 배열 · null 이 글로 뭉개지지 않는다
 * @details 결함이면 이 빌드가 모르는 설정 값(`"true"` 와 `true`)을 다시 쓸 때 형식이 바뀐다.
 */
SW_TEST_CASE( ReflectionContainersTest, RawJSONKeepsTheWrittenValue )
{
    const auto [read, bRead] = sw::JSONFields::readText<sw::RawJSONSubject>( R"({ "body": { "a": [ 1, "2" ] }, "text": "true", "flag": true, "none": null, "list": [ 1, 2 ] })", "Row" );
    SW_REQUIRE_TRUE( bRead );
    SW_EXPECT_EQUAL( sw::string( R"({"a":[1,"2"]})" ), read._body._text );
    SW_REQUIRE_EQUAL( size_t{ 4 }, read._listRest.size() );
    const sw::string arrExpected[] = { R"("true")", "true", "null", "[1,2]" };
    for ( size_t index = 0; index < SW_COUNT_OF( arrExpected ); ++index )
    {
        SW_EXPECT_EQUAL( arrExpected[index], read._listRest[index]._rawJSON._text );
    }

    // 배열은 글 처리기의 `1,2` 꼴로 읽히지 않는다. 쓰기는 원문의 값을 싣고, 빈 원문은 키를 쓰지 않는다.
    for ( const utf8* pRaw : { "[1,2]", R"("true")", "7" } )
    {
        sw::RawJSONSubject written;
        written._body._text            = pRaw;
        const sw::expected<sw::string> text = sw::JSONSerializer::serialize( &written, *sw::RawJSONSubject::StaticType() );
        SW_REQUIRE_TRUE( text.has_value() );
        sw::JSONDocument document;
        SW_REQUIRE_TRUE( document.parse( *text ) );
        SW_EXPECT_EQUAL( sw::string( pRaw ), document.getRoot().get( "body" ).describe() );
        const auto [reread, bReread] = sw::JSONFields::readProperties<sw::RawJSONSubject>( document.getRoot(), "Row" );
        SW_EXPECT_TRUE( bReread && reread._body.hasSameText( written._body ) );
    }
    const sw::RawJSONSubject       blank;
    const sw::expected<sw::string> blankText = sw::JSONSerializer::serialize( &blank, *sw::RawJSONSubject::StaticType() );
    SW_REQUIRE_TRUE( blankText.has_value() );
    SW_EXPECT_TRUE( blankText->find( "body" ) == sw::string::npos );

    SW_EXPECT_LOG( "JSONSerializer.RawTextInvalid" );
    sw::RawJSONSubject broken;
    broken._body._text = "{ x";
    SW_EXPECT_TRUE( sw::JSONSerializer::serialize( &broken, *sw::RawJSONSubject::StaticType() ).has_value() );
}

/**
 * @brief [ReflectionContainersTest] 구조체를 담은 맵 · optional 칸의 값도 같은 키 규칙으로 읽는다 — 멤버 이름이 키(열거자 · 글)이고, 틀린 키 · 모르는 칸 · 빠진 필수 칸은 오류다
 * @details null 은 값 없음이고, 덮어쓰기 읽기는 이미 있는 optional 값 위에 적은 칸만 얹는다. 새로 읽으면 적지 않은 칸은 기본값이다.
 */
SW_TEST_CASE( ReflectionContainersTest, JSONStructMapAndOptionalFollowTheKeyRules )
{
    const auto [read, bRead] =
        sw::JSONFields::readText<sw::StructMapSubject>( R"({ "states": { "Moving": { "count": 2 }, "Idle": { "count": 1, "label": "rest" } }, "names": { "a b": { "count": 7 } }, "choice": { "count": 3, "label": "x" } })", "Row" );
    SW_REQUIRE_TRUE( bRead );
    SW_REQUIRE_EQUAL( size_t{ 2 }, read._mapState.size() );
    const auto idle = read._mapState.find( sw::SampleStatus::Idle );
    SW_REQUIRE_TRUE( idle != read._mapState.end() );
    SW_EXPECT_EQUAL( sw::string( "rest" ), idle->second._label );
    const auto moving = read._mapState.find( sw::SampleStatus::Moving );
    SW_REQUIRE_TRUE( moving != read._mapState.end() );
    SW_EXPECT_EQUAL( 2, moving->second._count );
    SW_EXPECT_EQUAL( sw::string( "none" ), moving->second._label );
    const auto named = read._mapName.find( sw::string( "a b" ) );
    SW_REQUIRE_TRUE( named != read._mapName.end() );
    SW_EXPECT_EQUAL( 7, named->second._count );
    SW_REQUIRE_TRUE( read._choice.has_value() );
    SW_EXPECT_EQUAL( 3, read._choice->_count );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({ "choice": { "count": 5 } })" ) );
    sw::StructMapSubject overlay = read;
    SW_REQUIRE_TRUE( sw::JSONFields::overlayProperties( document.getRoot(), overlay, "Row" ) );
    SW_REQUIRE_TRUE( overlay._choice.has_value() );
    SW_EXPECT_EQUAL( 5, overlay._choice->_count );
    SW_EXPECT_EQUAL( sw::string( "x" ), overlay._choice->_label );
    SW_EXPECT_EQUAL( size_t{ 2 }, overlay._mapState.size() );
    const auto [replaced, bReplaced] = sw::JSONFields::readProperties<sw::StructMapSubject>( document.getRoot(), "Row" );
    SW_REQUIRE_TRUE( bReplaced );
    SW_REQUIRE_TRUE( replaced._choice.has_value() );
    SW_EXPECT_EQUAL( sw::string( "none" ), replaced._choice->_label );
    SW_EXPECT_TRUE( replaced._mapState.empty() );
    SW_REQUIRE_TRUE( document.parse( R"({ "choice": null })" ) );
    SW_REQUIRE_TRUE( sw::JSONFields::overlayProperties( document.getRoot(), overlay, "Row" ) );
    SW_EXPECT_FALSE( overlay._choice.has_value() );

    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    SW_EXPECT_FALSE( sw::JSONFields::readText<sw::StructMapSubject>( R"({ "states": { "Flying": { "count": 1 } } })", "Row" )._bValid );
    SW_EXPECT_FALSE( sw::JSONFields::readText<sw::StructMapSubject>( R"({ "names": [ { "count": 1 } ] })", "Row" )._bValid );
    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_FALSE( sw::JSONFields::readText<sw::StructMapSubject>( R"({ "names": { "a": { "count": 1, "lable": "x" } } })", "Row" )._bValid );
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( sw::JSONFields::readText<sw::StructMapSubject>( R"({ "choice": { "label": "x" } })", "Row" )._bValid );
    SW_EXPECT_LOG( "JSONFields.ExpectedObject" );
    SW_EXPECT_FALSE( sw::JSONFields::readText<sw::StructMapSubject>( R"({ "choice": 3 })", "Row" )._bValid );
}

/**
 * @brief [ReflectionContainersTest] 구조체를 담은 optional 칸은 씬 XML 에 자식 원소로 쓰이고 되읽힌다 — 빈 값은 적지 않고, 읽으면 옛 값이 남지 않는다. 빠진 필수 칸은 XML · JSON 이 같이 거절한다
 * @details 결함이면 구조체가 JSON 글 속성 하나로 적혀, 씬을 쓰는 사람이 "적지 않음" 을 0 인 구조체로 대신한다(그 0 이 칸의 `Min` 밖이라 세이브 되읽기가 컴포넌트째 거절됐다).
 */
SW_TEST_CASE( ReflectionContainersTest, OptionalStructIsAChildElementInXML )
{
    const sw::TypeInfo&  type = *sw::StructMapSubject::StaticType();
    sw::StructMapSubject written;
    const sw::string     blank = sw::XMLSerializer::serialize( &written, type );
    SW_EXPECT_TRUE_MSG( blank.find( "_choice" ) == sw::string::npos, blank.c_str() );
    written._choice.emplace();
    written._choice->_count = 3;
    written._choice->_label = "x";
    const sw::string xml    = sw::XMLSerializer::serialize( &written, type );
    SW_EXPECT_TRUE_MSG( xml.find( "<_choice " ) != sw::string::npos, xml.c_str() );

    sw::StructMapSubject read;
    SW_REQUIRE_TRUE_MSG( sw::XMLSerializer::deserialize( &read, type, xml ).isRead(), xml.c_str() );
    SW_REQUIRE_TRUE( read._choice.has_value() );
    SW_EXPECT_EQUAL( 3, read._choice->_count );
    SW_EXPECT_EQUAL( sw::string( "x" ), read._choice->_label );
    SW_REQUIRE_TRUE( sw::XMLSerializer::deserialize( &read, type, "<StructMapSubject><_choice _count=\"5\"/></StructMapSubject>" ).isRead() );
    SW_REQUIRE_TRUE( read._choice.has_value() );
    SW_EXPECT_EQUAL( sw::string( "none" ), read._choice->_label );
    SW_REQUIRE_TRUE( sw::XMLSerializer::deserialize( &read, type, blank ).isRead() );
    SW_EXPECT_FALSE( read._choice.has_value() );

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( sw::XMLSerializer::deserialize( &read, type, "<StructMapSubject><_choice _label=\"x\"/></StructMapSubject>" ).isRead() );
    SW_EXPECT_FALSE( sw::JSONSerializer::deserialize( &read, type, R"({ "_choice": { "_label": "x" } })" ).isRead() );
}

/**
 * @brief [ReflectionContainersTest] JSON 칸 쓰기(`JSONFields::writeProperties`)는 읽기와 같은 키 규칙이라, 쓴 객체를 `readProperties` 가 같은 값으로 읽는다 — 구조체 맵 · optional · 열린 이름 목록 · 바깥 키
 * @details 결함이면 구조체 원소가 칸 이름(`_count`)으로 적혀 읽기가 모르는 키로 거절하거나, 쓰는 코드가 키를 글자로 다시 적어야 한다(읽는 형식의 칸을 고쳐도 쓰기가 따라오지 않는다).
 *          기본값과 같은 칸은 필수가 아니면 적지 않고, `writeEveryField` 는 모두 적는다. 이미 있는 다른 키(주인이 쓰는 키)는 남는다.
 */
SW_TEST_CASE( ReflectionContainersTest, JSONWriteRoundTripsThroughTheKeyRules )
{
    sw::StructMapValueSubject idle;
    idle._count = 1;
    idle._label = "rest";
    sw::StructMapValueSubject named;
    named._count = 7;
    sw::StructMapSubject written;
    written._mapState.emplace( sw::SampleStatus::Idle, idle );
    written._mapName.emplace( sw::string( "a b" ), named );
    written._choice = idle;

    sw::JSONDocument    document;
    const sw::JSONValue root = document.makeObject();
    root.set( "owner" ).setInt( 3 );
    sw::JSONFields::writeProperties( root, written );
    SW_EXPECT_TRUE( root.has( "owner" ) );
    SW_EXPECT_TRUE( root.get( "states" ).get( "Idle" ).has( "count" ) );
    SW_EXPECT_FALSE( root.get( "names" ).get( "a b" ).has( "_count" ) );
    const auto isOwnerKey        = []( const utf8* pName ) { return sw::XMLNode::isSameName( pName, "owner" ); };
    const auto [reread, bReread] = sw::JSONFields::readProperties<sw::StructMapSubject>( root, "Row", +isOwnerKey );
    SW_REQUIRE_TRUE( bReread );
    SW_REQUIRE_EQUAL( size_t{ 1 }, reread._mapState.size() );
    SW_EXPECT_EQUAL( sw::string( "rest" ), reread._mapState.begin()->second._label );
    const auto rereadNamed = reread._mapName.find( sw::string( "a b" ) );
    SW_REQUIRE_TRUE( rereadNamed != reread._mapName.end() );
    SW_EXPECT_EQUAL( 7, rereadNamed->second._count );
    SW_REQUIRE_TRUE( reread._choice.has_value() );
    SW_EXPECT_EQUAL( 1, reread._choice->_count );

    // 기본값인 형식은 아무 키도 남기지 않는다. 모든 칸 쓰기도 빈 optional 은 적지 않는다.
    sw::JSONDocument    blankDocument;
    const sw::JSONValue blank = blankDocument.makeObject();
    sw::JSONFields::writeProperties( blank, sw::StructMapSubject{} );
    SW_EXPECT_EQUAL( size_t{ 0 }, blank.getMemberNames().size() );
    sw::JSONFields::writeEveryField( blank, sw::StructMapSubject{} );
    SW_EXPECT_TRUE( blank.has( "states" ) && blank.has( "names" ) );
    SW_EXPECT_FALSE( blank.has( "choice" ) );

    // 열린 이름 목록의 원문은 적힌 형식 그대로 제 이름의 키가 된다.
    const auto [raw, bRaw] = sw::JSONFields::readText<sw::RawJSONSubject>( R"({ "body": { "a": [ 1, "2" ] }, "text": "true", "flag": true, "none": null, "list": [ 1, 2 ] })", "Row" );
    SW_REQUIRE_TRUE( bRaw );
    sw::JSONDocument    rawDocument;
    const sw::JSONValue rawRoot = rawDocument.makeObject();
    sw::JSONFields::writeProperties( rawRoot, raw );
    SW_EXPECT_TRUE( rawRoot.get( "flag" ).isBool() && rawRoot.get( "text" ).isString() && rawRoot.get( "none" ).isNull() );
    const auto [rawReread, bRawReread] = sw::JSONFields::readProperties<sw::RawJSONSubject>( rawRoot, "Row" );
    SW_REQUIRE_TRUE( bRawReread );
    SW_EXPECT_EQUAL( raw._body._text, rawReread._body._text );
    SW_REQUIRE_EQUAL( raw._listRest.size(), rawReread._listRest.size() );
    for ( size_t index = 0; index < raw._listRest.size(); ++index )
    {
        SW_EXPECT_EQUAL( raw._listRest[index]._rawJSON._text, rawReread._listRest[index]._rawJSON._text );
    }

    // 바깥 키는 앞 밑줄째, 수는 손으로 적은 꼴(0.27)로 쓴다.
    sw::ExactNameSubject keyed;
    keyed._minimum = 4;
    keyed._plain   = 0.27f;
    sw::JSONDocument    keyedDocument;
    const sw::JSONValue keyedRoot = keyedDocument.makeObject();
    sw::JSONFields::writeProperties( keyedRoot, keyed );
    SW_EXPECT_TRUE( keyedRoot.has( "_minWait" ) );
    SW_EXPECT_EQUAL( sw::string( "0.27" ), keyedRoot.get( "plain" ).describe() );
    const auto [keyedReread, bKeyedReread] = sw::JSONFields::readProperties<sw::ExactNameSubject>( keyedRoot, "Material" );
    SW_EXPECT_TRUE( bKeyedReread && keyedReread._minimum == 4 && keyedReread._plain == 0.27f );

    // 벡터 칸은 글로 쓰고, 비밀을 품은 칸은 쓰지 않고 알린다.
    SW_EXPECT_LOG( "JSONFields.SecretNotWritten" );
    sw::VectorShapeSubject shape;
    shape._offset = sw::float3{ 1.0f, 2.0f, 3.0f };
    sw::JSONDocument    shapeDocument;
    const sw::JSONValue shapeRoot = shapeDocument.makeObject();
    sw::JSONFields::writeProperties( shapeRoot, shape );
    SW_EXPECT_TRUE( shapeRoot.get( "offset" ).isString() );
    SW_EXPECT_FALSE( shapeRoot.has( "listToken" ) );
    const auto [shapeReread, bShapeReread] = sw::JSONFields::readProperties<sw::VectorShapeSubject>( shapeRoot, "Shape" );
    SW_REQUIRE_TRUE( bShapeReread );
    SW_EXPECT_NEAR( 2.0f, shapeReread._offset._y, 1e-6f );
}

/**
 * @brief [ReflectionContainersTest] JSON 키 읽기도 XML 과 같은 규칙이다. 적지 않은 칸은 기본값이고, 덮어쓰기 읽기만 지금 값을 둔다
 */
SW_TEST_CASE( ReflectionContainersTest, JSONKeyReadDefaultsUnwrittenValuesAndOverlayKeepsThem )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({ "pick": "Beta" })" ) );
    const sw::JSONValue root = document.getRoot();

    const auto makeDirty = []()
    {
        sw::OptionalFieldSubject dirty;
        dirty._delay = sw::Duration::fromSeconds( 9 );
        dirty._pick  = sw::TestTrailingCountEnum::Alpha;
        dirty._after = 7;
        return dirty;
    };

    auto [fresh, bFreshRead] = sw::JSONFields::readProperties<sw::OptionalFieldSubject>( root, "Row" );
    SW_REQUIRE_TRUE( bFreshRead );
    SW_EXPECT_TRUE( fresh._pick == sw::TestTrailingCountEnum::Beta );
    SW_EXPECT_FALSE( fresh._delay.has_value() );
    SW_EXPECT_EQUAL( 0, fresh._after );

    sw::OptionalFieldSubject overlay = makeDirty();
    SW_REQUIRE_TRUE( sw::JSONFields::overlayProperties( root, overlay, "Row" ) );
    SW_EXPECT_TRUE( overlay._pick == sw::TestTrailingCountEnum::Beta );
    SW_EXPECT_TRUE( overlay._delay == sw::Duration::fromSeconds( 9 ) );
    SW_EXPECT_EQUAL( 7, overlay._after );
}

/**
 * @brief [ReflectionContainersTest] 바깥 문서 읽기는 모르는 키를 무시 목록에 모으고, 설정 읽기는 같은 문서를 거절한다. 비밀 칸은 `SecretText` 로 옮기고 빈 비밀 · 빠진 비밀은 오류다
 * @details 서비스 계정 키 파일(`type` · `auth_uri`)과 스토어 응답은 키가 늘어나는 바깥 문서라 읽기가 깨지면 안 된다. 중첩 객체의 모르는 키는 경로째 모은다.
 */
SW_TEST_CASE( ReflectionContainersTest, JSONExternalReadCollectsUnknownKeysAndMovesSecret )
{
    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_LOG( "JSONFields.SecretUnreadable" );
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({ "type": "service_account", "client_email": "a@b", "private_key": "-----BEGIN TEST-----", "nested": { "after": 3, "extra": 1 } })" ) );

    sw::vector<sw::string> listIgnored;
    auto [external, bRead] = sw::JSONFields::readExternal<sw::ExternalDocumentSubject>( document.getRoot(), "Key", listIgnored );
    SW_REQUIRE_TRUE( bRead );
    SW_EXPECT_TRUE( external._clientEmail == "a@b" );
    SW_EXPECT_TRUE( external._privateKey.reveal() == "-----BEGIN TEST-----" );
    SW_EXPECT_EQUAL( 3, external._nested._after );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listIgnored.size() );
    SW_EXPECT_TRUE( sw::VectorUtil::contains( listIgnored, sw::string( "Key.type" ) ) );
    SW_EXPECT_TRUE( sw::VectorUtil::contains( listIgnored, sw::string( "Key.nested.extra" ) ) );

    // 우리 설정 파일은 같은 키를 오타로 본다
    SW_EXPECT_FALSE( sw::JSONFields::readProperties<sw::ExternalDocumentSubject>( document.getRoot(), "Key" )._bValid );

    sw::JSONDocument emptySecret;
    SW_REQUIRE_TRUE( emptySecret.parse( R"({ "client_email": "a@b", "private_key": "" })" ) );
    listIgnored.clear();
    SW_EXPECT_FALSE( sw::JSONFields::readExternal<sw::ExternalDocumentSubject>( emptySecret.getRoot(), "Key", listIgnored )._bValid );

    sw::JSONDocument missingSecret;
    SW_REQUIRE_TRUE( missingSecret.parse( R"({ "client_email": "a@b" })" ) );
    SW_EXPECT_FALSE( sw::JSONFields::readExternal<sw::ExternalDocumentSubject>( missingSecret.getRoot(), "Key", listIgnored )._bValid );
}

/**
 * @brief [ReflectionContainersTest] 구조체 원소 벡터는 원소마다 같은 규칙으로 읽는다. 바깥 문서는 원소의 모르는 키를 `<키>[<번호>]` 경로로 모으고, 설정 읽기는 오류로 본다
 * @details 스토어 응답의 품목 배열은 판이 오르면 키가 는다. `LooseNumber` 칸이라 숫자로 온 글 칸 · 글로 온 정수 칸도 읽는다(스팀 응답이 두 꼴을 섞어 보낸다). 원소의 필수 키 · 범위 · 꼴 오류는 문서째 실패다.
 */
SW_TEST_CASE( ReflectionContainersTest, JSONExternalReadsStructElements )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({ "items": [ { "itemid": "100", "qty": 1, "vat": 0 }, { "itemid": 200, "qty": "3" } ] })" ) );
    sw::vector<sw::string> listIgnored;
    auto [list, bRead] = sw::JSONFields::readExternal<sw::ExternalListSubject>( document.getRoot(), "Answer", listIgnored );
    SW_REQUIRE_TRUE( bRead );
    SW_REQUIRE_EQUAL( size_t{ 2 }, list._listItem.size() );
    SW_EXPECT_TRUE( list._listItem[0]._itemID == "100" );
    SW_EXPECT_EQUAL( int64{ 1 }, list._listItem[0]._quantity );
    SW_EXPECT_TRUE( list._listItem[1]._itemID == "200" );
    SW_EXPECT_EQUAL( int64{ 3 }, list._listItem[1]._quantity );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIgnored.size() );
    SW_EXPECT_TRUE( listIgnored[0] == "Answer.items[0].vat" );

    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_FALSE( sw::JSONFields::readProperties<sw::ExternalListSubject>( document.getRoot(), "Answer" )._bValid );

    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "JSONFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "JSONFields.ExpectedObject" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    for ( const char* pBody : { R"({ "items": [ { "qty": 1 } ] })", R"({ "items": [ { "itemid": "1", "qty": 0 } ] })", R"({ "items": [ { "itemid": "1", "qty": 1 }, 7 ] })",
                                R"({ "items": { "itemid": "1", "qty": 1 } })", R"({ "items": [ { "itemid": "1", "qty": "x" } ] })" } )
    {
        sw::JSONDocument broken;
        SW_REQUIRE_TRUE( broken.parse( pBody ) );
        listIgnored.clear();
        SW_EXPECT_FALSE_MSG( sw::JSONFields::readExternal<sw::ExternalListSubject>( broken.getRoot(), "Answer", listIgnored )._bValid, pBody );
    }
}

/**
 * @brief [ReflectionContainersTest] 바깥 문서는 JSON 형식이 칸 형식과 맞을 때만 읽는다. 글 칸은 글, 정수 칸은 정수로 적은 수, 불리언 칸은 true · false 다. `LooseNumber` 칸만 숫자 · 숫자 글을 둘 다 받는다
 * @details 글 처리기는 숫자 · 객체의 덤프 글을, 수 처리기는 숫자 글을, 불리언 처리기는 "yes" · 1 을 받는다. 서명한 토큰의 `iss` 나 영수증 수량이 다른 형식으로 와도 읽히지 않게 한다.
 *          정수는 JSON 정수 그대로 읽어 2^53 밖도 정확하고, int64 밖(2^63)은 거절한다. 설정 파일 읽기(`readProperties`)는 이 검사를 하지 않는다.
 */
SW_TEST_CASE( ReflectionContainersTest, JSONExternalScalarShapeMustMatch )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({ "text": "a", "count": 9007199254740993, "flag": true, "ratio": 1, "when": null, "looseText": 123, "looseCount": "42" })" ) );
    sw::vector<sw::string> listIgnored;
    auto [subject, bRead] = sw::JSONFields::readExternal<sw::ExternalScalarSubject>( document.getRoot(), "Answer", listIgnored );
    SW_REQUIRE_TRUE( bRead );
    SW_EXPECT_TRUE( subject._text == "a" );
    SW_EXPECT_EQUAL( int64{ 9007199254740993 }, subject._count );
    SW_EXPECT_TRUE( subject._bFlag );
    SW_EXPECT_EQUAL( 1.0f, subject._ratio );
    SW_EXPECT_FALSE( subject._when.has_value() );
    SW_EXPECT_TRUE( subject._looseText == "123" );
    SW_EXPECT_EQUAL( int64{ 42 }, subject._looseCount );

    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    for ( const char* pBody : { R"({ "text": 5 })", R"({ "text": { "a": 1 } })", R"({ "text": [ "a" ] })", R"({ "text": null })", R"({ "count": 1.5 })", R"({ "count": 3.0 })",
                                R"({ "count": 1e3 })", R"({ "count": "3" })", R"({ "count": 9223372036854775808 })", R"({ "flag": "yes" })", R"({ "flag": 1 })", R"({ "ratio": "0.5" })",
                                R"({ "when": "1700000000000" })", R"({ "looseText": 1.5 })", R"({ "looseCount": true })", R"({ "looseCount": 2.5 })" } )
    {
        sw::JSONDocument broken;
        SW_REQUIRE_TRUE( broken.parse( pBody ) );
        listIgnored.clear();
        SW_EXPECT_FALSE_MSG( sw::JSONFields::readExternal<sw::ExternalScalarSubject>( broken.getRoot(), "Answer", listIgnored )._bValid, pBody );
    }

    // 우리가 쓰는 설정 파일 읽기는 처리기의 글 읽기 그대로다(숫자 글 · "yes" · 숫자로 쓴 글을 받는다)
    sw::JSONDocument settings;
    SW_REQUIRE_TRUE( settings.parse( R"({ "text": 5, "count": "3", "flag": "yes" })" ) );
    auto [loose, bLooseRead] = sw::JSONFields::readProperties<sw::ExternalScalarSubject>( settings.getRoot(), "Settings" );
    SW_REQUIRE_TRUE( bLooseRead );
    SW_EXPECT_TRUE( loose._text == "5" );
    SW_EXPECT_EQUAL( int64{ 3 }, loose._count );
    SW_EXPECT_TRUE( loose._bFlag );
}

/**
 * @brief [ReflectionContainersTest] 글 칸은 `ValueSerializer::kMaxTextFieldBytes` 바이트까지 받는다. 한 바이트라도 넘으면 XML · JSON 모두 그 칸의 읽기 오류이고 값은 비어 있다
 */
SW_TEST_CASE( ReflectionContainersTest, TextFieldLongerThanTheLimitIsAFieldError )
{
    const sw::string atLimit( static_cast<size_t>( sw::ValueSerializer::kMaxTextFieldBytes ), 'a' );
    const sw::string overLimit( atLimit.size() + 1, 'a' );
    const auto       makeJSON = []( const sw::string& text )
    {
        sw::string body = "{ \"text\": \"";
        body += text;
        body += "\" }";
        return body;
    };

    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Row" );
    root.setAttribute( "text", sw::string_view{ atLimit } );
    auto [fits, bFitsRead] = sw::XMLFields::readPropertiesAndReport<sw::ExternalScalarSubject>( root, "Row" );
    SW_REQUIRE_TRUE( bFitsRead );
    SW_EXPECT_EQUAL( atLimit.size(), fits._text.size() );

    sw::JSONDocument json;
    SW_REQUIRE_TRUE( json.parse( makeJSON( atLimit ) ) );
    auto [jsonFits, bJSONFitsRead] = sw::JSONFields::readProperties<sw::ExternalScalarSubject>( json.getRoot(), "Row" );
    SW_REQUIRE_TRUE( bJSONFitsRead );
    SW_EXPECT_EQUAL( atLimit.size(), jsonFits._text.size() );

    SW_EXPECT_LOG( "Serialization.TextTooLong" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    sw::XMLDocument   longDocument;
    const sw::XMLNode longRoot = longDocument.appendRoot( "Row" );
    longRoot.setAttribute( "text", sw::string_view{ overLimit } );
    auto [tooLong, bLongRead] = sw::XMLFields::readPropertiesAndReport<sw::ExternalScalarSubject>( longRoot, "Row" );
    SW_EXPECT_FALSE( bLongRead );
    SW_EXPECT_TRUE( tooLong._text.empty() );

    sw::JSONDocument longJSON;
    SW_REQUIRE_TRUE( longJSON.parse( makeJSON( overLimit ) ) );
    auto [jsonTooLong, bJSONLongRead] = sw::JSONFields::readProperties<sw::ExternalScalarSubject>( longJSON.getRoot(), "Row" );
    SW_EXPECT_FALSE( bJSONLongRead );
    SW_EXPECT_TRUE( jsonTooLong._text.empty() );
}

/**
 * @brief [ReflectionContainersTest] 벡터 칸은 글 · 숫자 배열 · 축 객체(VRM 0.x)를 받고, 축이 빠지거나 모르는 축이 있으면 거절한다. 비밀 컨테이너는 값을 로그에 싣지 않고 거절한다
 * @details 비밀 컨테이너는 글 처리기가 늘 실패해 예전에는 `ValueUnreadable` 오류 글에 배열 값(토큰)이 그대로 남았다.
 */
SW_TEST_CASE( ReflectionContainersTest, JSONVectorShapesAndSecretContainer )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({ "offset": { "z": 3, "x": 1, "y": 2 }, "tint": [0.5, 0.25, 1, 1] })" ) );
    auto [shape, bRead] = sw::JSONFields::readProperties<sw::VectorShapeSubject>( document.getRoot(), "Shape" );
    SW_REQUIRE_TRUE( bRead );
    SW_EXPECT_TRUE( shape._offset == sw::float3( 1.0f, 2.0f, 3.0f ) );
    SW_EXPECT_TRUE( shape._tint == sw::float4( 0.5f, 0.25f, 1.0f, 1.0f ) );

    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    sw::JSONDocument badAxis;
    SW_REQUIRE_TRUE( badAxis.parse( R"({ "offset": { "x": 1, "y": 2, "q": 3 } })" ) );
    SW_EXPECT_FALSE( sw::JSONFields::readProperties<sw::VectorShapeSubject>( badAxis.getRoot(), "Shape" )._bValid );
    sw::JSONDocument missingAxis;
    SW_REQUIRE_TRUE( missingAxis.parse( R"({ "offset": { "x": 1, "z": 3 } })" ) );
    SW_EXPECT_FALSE( sw::JSONFields::readProperties<sw::VectorShapeSubject>( missingAxis.getRoot(), "Shape" )._bValid );

    SW_EXPECT_LOG( "JSONFields.SecretShapeUnsupported" );
    sw::JSONDocument secretList;
    SW_REQUIRE_TRUE( secretList.parse( R"({ "listToken": ["token-a", "token-b"] })" ) );
    SW_EXPECT_FALSE( sw::JSONFields::readProperties<sw::VectorShapeSubject>( secretList.getRoot(), "Shape" )._bValid );
}

/**
 * @brief [ReflectionContainersTest] 직접 적은 `Name` 은 앞 밑줄째 키로 읽고, 밑줄을 뗀 철자는 모르는 키다. 다른 칸은 C++ 이름 규칙 그대로다
 * @details 유니티 셰이더 프로퍼티(`_Color`)와 부하 시나리오(`_minWait`) 키는 앞 밑줄이 키의 일부다.
 */
SW_TEST_CASE( ReflectionContainersTest, JSONExactNameKeepsLeadingUnderscore )
{
    const sw::TypeInfo& typeInfo = *sw::ExactNameSubject::StaticType();
    SW_REQUIRE_EQUAL( size_t{ 3 }, typeInfo._listProperty.size() );
    SW_EXPECT_TRUE( sw::XMLFields::getAttributeName( typeInfo._listProperty[0] ) == "_Color" );
    SW_EXPECT_TRUE( sw::XMLFields::getAttributeName( typeInfo._listProperty[1] ) == "_minWait" );
    SW_EXPECT_TRUE( sw::XMLFields::getAttributeName( typeInfo._listProperty[2] ) == "plain" );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({ "_Color": [1, 0.5, 0, 1], "_minWait": 20, "plain": 2 })" ) );
    auto [subject, bRead] = sw::JSONFields::readProperties<sw::ExactNameSubject>( document.getRoot(), "Material" );
    SW_REQUIRE_TRUE( bRead );
    SW_EXPECT_TRUE( subject._color == sw::float4( 1.0f, 0.5f, 0.0f, 1.0f ) );
    SW_EXPECT_EQUAL( int32{ 20 }, subject._minimum );
    SW_EXPECT_EQUAL( 2.0f, subject._plain );

    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    sw::JSONDocument stripped;
    SW_REQUIRE_TRUE( stripped.parse( R"({ "Color": [1, 0.5, 0, 1] })" ) );
    SW_EXPECT_FALSE( sw::JSONFields::readProperties<sw::ExactNameSubject>( stripped.getRoot(), "Material" )._bValid );
}

/**
 * @brief [ReflectionContainersTest] 차이 저장이 견주는 값 비교는 optional 의 빈 값과 0 을 다르게 본다
 * @details 프리팹 덮어쓰기 · 기본값 생략이 이 비교 하나를 쓴다(`PropertySerializer::isPropertyValueEqual`). 빈 값과 0 이 같다고 보면 적은 0 이 저장에서 빠진다.
 */
SW_TEST_CASE( ReflectionContainersTest, OptionalFieldDiffSeesEmptyAndZeroAsDifferent )
{
    const sw::TypeInfo* pType = sw::OptionalFieldSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pDelay = pType->findProperty( "_delay" );
    SW_REQUIRE_NOT_NULL( pDelay );
    const sw::SerializeContext& context = sw::SerializeContext::getDefault( sw::SerializePurpose::Authoring );

    sw::OptionalFieldSubject empty;
    sw::OptionalFieldSubject zero;
    zero._delay = sw::Duration::zero();
    sw::OptionalFieldSubject zeroAgain;
    zeroAgain._delay = sw::Duration::zero();
    sw::OptionalFieldSubject quarter;
    quarter._delay = sw::Duration::fromMilliseconds( 250 );

    SW_EXPECT_FALSE( sw::PropertySerializer::isPropertyValueEqual( *pDelay, sw::ObjectAddress{ &empty }, sw::ObjectAddress{ &zero }, context ) );
    SW_EXPECT_TRUE( sw::PropertySerializer::isPropertyValueEqual( *pDelay, sw::ObjectAddress{ &zero }, sw::ObjectAddress{ &zeroAgain }, context ) );
    SW_EXPECT_FALSE( sw::PropertySerializer::isPropertyValueEqual( *pDelay, sw::ObjectAddress{ &zero }, sw::ObjectAddress{ &quarter }, context ) );

    // 값 옮기기도 빈 값을 옮긴다(덮어쓰기를 지우는 길).
    sw::OptionalFieldSubject target = quarter;
    SW_EXPECT_TRUE( sw::PropertySerializer::copyPropertyValue( *pDelay, sw::ObjectAddress{ &empty }, sw::MutableObjectAddress{ &target }, context ) );
    SW_EXPECT_FALSE( target._delay.has_value() );
}

SW_TEST_FILE_END()
