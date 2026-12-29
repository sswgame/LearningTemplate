// 에셋 경로 순회(`ComponentAssetPathUtil::forEachAssetPath`) — 중첩 구조체 · 구조체 시퀀스 · 참조 시퀀스 안까지 내려가고 그 자리를 바꾼다.
#include "pch.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/AssetRefSample.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestComponentAssetPathUtil )

using namespace sw;

namespace
{
    /** @struct ComponentAssetPathUtilTestAccess @brief `ComponentAssetPathUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ComponentAssetPathUtilTestAccess
    {
        static constexpr const utf8* kForEachTypeAssetPath = "forEachTypeAssetPath";

        static void forEachAssetPath( const TypeInfo& type, void* pInstance, const ComponentAssetPathUtil::Visitor& visit ) { test::ReflectedMethod<void( const TypeInfo&, void*, const ComponentAssetPathUtil::Visitor& )>::callStatic<ComponentAssetPathUtil>( kForEachTypeAssetPath, type, pInstance, visit ); }
    };
} // namespace

/**
 * @brief [ComponentAssetPathUtilTest] 에셋 경로 순회가 구조체 칸 · 구조체 시퀀스 원소 · 참조 시퀀스 원소 안의 경로까지 내려가고, 맨 위 칸을 알려 주며, 그 자리를 바꿀 수 있다.
 * @details 예전에는 맨 위 스칼라 칸만 읽어 핫 리로드 · 프리로드 · 옮김 반영이 중첩 안의 경로를 놓쳤다(감사 P0-4). 테스트는 순회 도우미와 같은 층에 둔다(에셋 층 테스트는 컴포넌트 층을 못 본다).
 */
SW_TEST_CASE( ComponentAssetPathUtilTest, AssetPathWalkReachesNestedValues )
{
    AssetRefSampleHolder holder;
    SW_REQUIRE_TRUE( holder._inner._reference.assign( "game/a/inner.reftarget.xml" ) );
    holder._listInner.resize( 1 );
    SW_REQUIRE_TRUE( holder._listInner[0]._reference.assign( "game/a/listed.reftarget.xml" ) );
    holder._listInner[0]._listReference.resize( 1 );
    SW_REQUIRE_TRUE( holder._listInner[0]._listReference[0].assign( "game/a/deep.reftarget.xml" ) );

    vector<string> listPath;
    vector<string> listTop;
    ComponentAssetPathUtilTestAccess::forEachAssetPath( *AssetRefSampleHolder::StaticType(), &holder, SW_DELEGATE_LAMBDA( ComponentAssetPathUtil::Visitor, [&listPath, &listTop]( const ComponentAssetPathUtil::Value& value )
    {
        if ( value.getPath().empty() )
            return;
        listPath.emplace_back( value.getPath() );
        listTop.emplace_back( value._pTopProperty->_name.c_str() );
        if ( value.getPath() == "game/a/deep.reftarget.xml" )
            SW_EXPECT_TRUE( value.assign( "game/b/deep.reftarget.xml" ) );
    } ) );
    SW_EXPECT_TRUE( ( listPath == vector<string>{ "game/a/inner.reftarget.xml", "game/a/listed.reftarget.xml", "game/a/deep.reftarget.xml" } ) );
    SW_EXPECT_TRUE( ( listTop == vector<string>{ "_inner", "_listInner", "_listInner" } ) );
    SW_EXPECT_TRUE( holder._listInner[0]._listReference[0] == "game/b/deep.reftarget.xml" );
}

/**
 * @brief [ComponentAssetPathUtilTest] 데이터 경로(`DataPath`) 칸과 그 시퀀스도 돌고, 데이터 읽기와 같은 처리기로 바뀐다. 글 목록(`<item>`)은 원소마다 읽힌다
 */
SW_TEST_CASE( ComponentAssetPathUtilTest, AssetPathWalkReachesDataPaths )
{
    AssetRefSampleHolder holder;
    const string         xml = "<AssetRefSampleHolder _dataPath=\"game/a/data.xml\"><_listDataPath><item>game/a/one.xml</item><item>game/a/two.xml</item></_listDataPath></AssetRefSampleHolder>";
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( &holder, *AssetRefSampleHolder::StaticType(), xml ).isRead() );

    vector<string> listPath;
    ComponentAssetPathUtilTestAccess::forEachAssetPath( *AssetRefSampleHolder::StaticType(), &holder, SW_DELEGATE_LAMBDA( ComponentAssetPathUtil::Visitor, [&listPath]( const ComponentAssetPathUtil::Value& value )
    {
        if ( value.getPath().empty() )
            return;
        listPath.emplace_back( value.getPath() );
        if ( value.getPath() == "game/a/two.xml" )
            SW_EXPECT_TRUE( value.assign( "game/b/two.xml" ) );
    } ) );
    SW_EXPECT_TRUE( ( listPath == vector<string>{ "game/a/data.xml", "game/a/one.xml", "game/a/two.xml" } ) );
    SW_REQUIRE_TRUE( holder._listDataPath.size() == 2 );
    SW_EXPECT_TRUE( holder._listDataPath[1] == "game/b/two.xml" );
}

SW_TEST_FILE_END()
