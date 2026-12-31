#include "pch.h"

#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderVersion.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialXMLTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMaterialParameterCollection )

using namespace sw;

namespace
{
    /** @struct MaterialParameterCollectionTestAccess @brief `MaterialParameterCollection` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialParameterCollectionTestAccess
    {
        static constexpr const utf8* kReplaceValues = "replaceValues";

        static void replaceValues( MaterialParameterCollection& self, const MaterialParameterCollectionDef& desc ) { test::ReflectedMethod<void( const MaterialParameterCollectionDef& )>::call( self, kReplaceValues, desc ); }
    };

    struct MaterialParameterCollectionTestUtil
    {
        static MaterialParameterCollectionDef makeDesc()
        {
            MaterialParameterCollectionDef      desc;
            MaterialParameterCollectionEntryDef tint;
            tint._name  = "Tint";
            tint._value = float4{ 1.0f, 0.5f, 0.25f, 1.0f };
            desc._listParameter.push_back( tint );
            return desc;
        }
    };
    using Util = MaterialParameterCollectionTestUtil;
} // namespace

/** @brief [MaterialParameterCollectionTest] 값을 바꾸면 세대가 오르고, 같은 값은 그대로이며, 없는 이름은 오류다 */
SW_TEST_CASE( MaterialParameterCollectionTest, SetValueBumpsTheGeneration )
{
    SW_EXPECT_LOG( "MaterialParameterCollection.UnknownParameter" );
    MaterialParameterCollection collection{ Util::makeDesc() };
    const hashed_string         tint( "Tint" );
    const uint32                first = collection.getGeneration();
    const float4*               pTint = collection.findValue( tint );
    SW_REQUIRE_NOT_NULL( pTint );
    SW_EXPECT_NEAR( 0.5f, pTint->_y, 0.0f );

    SW_EXPECT_TRUE( collection.setValue( tint, *pTint ) );
    SW_EXPECT_EQUAL( first, collection.getGeneration() );
    SW_EXPECT_TRUE( collection.setValue( tint, float4{ 0.0f, 0.0f, 1.0f, 1.0f } ) );
    SW_EXPECT_TRUE( collection.getGeneration() != first );
    SW_EXPECT_NEAR( 1.0f, collection.findValue( tint )->_z, 0.0f );

    SW_EXPECT_FALSE( collection.setValue( hashed_string( "Nope" ), float4{} ) );
    SW_EXPECT_TRUE( collection.findValue( hashed_string( "Nope" ) ) == nullptr );
}

/** @brief [MaterialParameterCollectionTest] 다시 읽은 파일 값으로 제자리에서 바꾸면 세대가 오르고 런타임 값 · 없어진 이름은 파일을 따른다(핫 리로드) */
SW_TEST_CASE( MaterialParameterCollectionTest, ReplaceValuesFollowsTheReloadedFile )
{
    MaterialParameterCollection collection{ Util::makeDesc() };
    const hashed_string         tint( "Tint" );
    SW_REQUIRE_TRUE( collection.setValue( tint, float4{ 0.0f, 0.0f, 0.0f, 1.0f } ) );
    const uint32 before = collection.getGeneration();

    MaterialParameterCollectionDef      reloaded;
    MaterialParameterCollectionEntryDef wind;
    wind._name  = "Wind";
    wind._value = float4{ 3.0f, 0.0f, 0.0f, 0.0f };
    reloaded._listParameter.push_back( wind );
    MaterialParameterCollectionTestAccess::replaceValues( collection, reloaded );

    SW_EXPECT_TRUE( collection.getGeneration() != before );
    SW_EXPECT_TRUE( collection.findValue( tint ) == nullptr );
    const float4* pWind = collection.findValue( hashed_string( "Wind" ) );
    SW_REQUIRE_NOT_NULL( pWind );
    SW_EXPECT_NEAR( 3.0f, pWind->_x, 0.0f );

    // 같은 파일을 다시 읽어도 세대는 오른다 — 쥔 머티리얼이 한 번 더 패킹할 뿐 틀린 값이 남지 않는다.
    const uint32 second = collection.getGeneration();
    MaterialParameterCollectionTestAccess::replaceValues( collection, reloaded );
    SW_EXPECT_TRUE( collection.getGeneration() != second );
}

/**
 * @brief [MaterialParameterCollectionTest] 게임 인스턴스 경계의 되돌리기는 런타임 값을 마지막으로 읽은 파일 값으로 돌리고 그 수를 낸다. 바뀐 것이 없으면 세대가 그대로다
 * @details 변이: 되돌리지 않으면 다음 인스턴스의 '전' 사진이 앞 인스턴스의 '후' 값으로 그려진다(mat_param_collection 두 번 이어). 다시 읽은 파일이 정본이라 되돌릴 값도 따라간다.
 */
SW_TEST_CASE( MaterialParameterCollectionTest, RestoreFileValuesUndoesRuntimeEdits )
{
    MaterialParameterCollection collection{ Util::makeDesc() };
    const hashed_string         tint( "Tint" );
    const uint32                untouched = collection.getGeneration();
    SW_EXPECT_EQUAL( 0u, collection.restoreFileValues() );
    SW_EXPECT_EQUAL( untouched, collection.getGeneration() );

    SW_REQUIRE_TRUE( collection.setValue( tint, float4{ 0.1f, 0.2f, 0.9f, 1.0f } ) );
    const uint32 edited = collection.getGeneration();
    SW_EXPECT_EQUAL( 1u, collection.restoreFileValues() );
    SW_EXPECT_TRUE( collection.getGeneration() != edited );
    SW_EXPECT_NEAR( 0.5f, collection.findValue( tint )->_y, 0.0f );

    MaterialParameterCollectionDef reloaded = Util::makeDesc();
    reloaded._listParameter[0]._value       = float4{ 0.0f, 1.0f, 0.0f, 1.0f };
    MaterialParameterCollectionTestAccess::replaceValues( collection, reloaded );
    SW_REQUIRE_TRUE( collection.setValue( tint, float4{ 1.0f, 1.0f, 1.0f, 1.0f } ) );
    SW_EXPECT_EQUAL( 1u, collection.restoreFileValues() );
    SW_EXPECT_NEAR( 0.0f, collection.findValue( tint )->_x, 0.0f );
}

/** @brief [MaterialParameterCollectionTest] 이름이 비거나 겹치면 읽기 오류다 */
SW_TEST_CASE( MaterialParameterCollectionTest, ValidateRejectsBadNames )
{
    SW_EXPECT_LOG( "MaterialParameterCollection.BadName" );
    MaterialParameterCollectionDef desc = Util::makeDesc();
    SW_EXPECT_TRUE( ValidationContext::validateAndReport( desc, "test" ) );
    desc._listParameter.push_back( desc._listParameter[0] );
    SW_EXPECT_FALSE( ValidationContext::validateAndReport( desc, "test" ) );
}

/**
 * @brief [MaterialParameterCollectionTest] 전역 칸을 가진 값은 프레임 상수로 나가고 머티리얼 세대를 올리지 않는다 — 한 칸을 둘이 먹이면 읽기 오류, 빠진 칸이 있으면 false 다
 * @details 변이: 전역 값이 세대를 올리면 날씨가 흐르는 동안 장면의 모든 머티리얼 원소를 매 프레임 다시 맞춘다.
 */
SW_TEST_CASE( MaterialParameterCollectionTest, GlobalValuesGoToTheFrameConstants )
{
    MaterialParameterCollectionDef desc;
    desc._listParameter.resize( 3 );
    desc._listParameter[0]._name   = "Weather";
    desc._listParameter[0]._value  = float4{ 0.5f, 0.25f, 0.0f, 10.0f };
    desc._listParameter[0]._global = MaterialGlobalSlot::Weather;
    desc._listParameter[1]._name   = "Rain";
    desc._listParameter[1]._global = MaterialGlobalSlot::Rain;
    desc._listParameter[2]._name   = "Tint";
    SW_EXPECT_TRUE( ValidationContext::validateAndReport( desc, "globals" ) );

    MaterialParameterCollection collection{ desc };
    const uint32                generation = collection.getGeneration();
    SW_EXPECT_TRUE( collection.isGlobal( hashed_string( "Weather" ) ) );
    SW_EXPECT_FALSE( collection.isGlobal( hashed_string( "Tint" ) ) );
    SW_EXPECT_TRUE( collection.setValue( hashed_string( "Rain" ), float4{ 0.75f, 0.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( generation, collection.getGeneration() );
    SW_EXPECT_TRUE( collection.setValue( hashed_string( "Tint" ), float4{ 1.0f, 0.0f, 0.0f, 1.0f } ) );
    SW_EXPECT_TRUE( generation != collection.getGeneration() );

    MaterialGlobals globals;
    SW_EXPECT_TRUE( collection.writeGlobals( globals ) );
    SW_EXPECT_NEAR( 0.5f, globals._arrValue[MaterialGlobal::Weather]._x, 1e-6f );
    SW_EXPECT_NEAR( 10.0f, globals._arrValue[MaterialGlobal::Weather]._w, 1e-6f );
    SW_EXPECT_NEAR( 0.75f, globals._arrValue[MaterialGlobal::Rain]._x, 1e-6f );

    desc._listParameter[1]._global = MaterialGlobalSlot::None;
    SW_EXPECT_FALSE( MaterialParameterCollection{ desc }.writeGlobals( globals ) );
    SW_EXPECT_LOG( "MaterialParameterCollection.GlobalRepeated" );
    desc._listParameter[1]._global = MaterialGlobalSlot::Weather;
    SW_EXPECT_FALSE( ValidationContext::validateAndReport( desc, "globals" ) );
}

/**
 * @brief [MaterialParameterCollectionTest] 화면 속도의 지난 환경 시간은 지난번 그린 시간이고, 처음 프레임 · 시간이 뒤로 간 프레임은 이번 시간이다
 * @details 변이: 지난 시간 대신 이번 시간을 넘기면 바람에 흔들리는 정점의 속도가 0 이 되어 TAA 가 잎을 서 있는 것으로 섞는다(잔상).
 *          처음 프레임에 0 을 넘기면 지난 위치가 바람 시간 0 의 자세라 첫 프레임 모션 블러가 식생 전체를 번지게 한다.
 */
SW_TEST_CASE( MaterialParameterCollectionTest, PreviousEnvironmentTimeIsLastDrawnTime )
{
    MaterialGlobals previous;
    MaterialGlobals current;
    current._arrValue[MaterialGlobal::Environment]._w = 2.0f;
    SW_EXPECT_NEAR( 2.0f, MaterialGlobals::selectPreviousEnvironmentTime( previous, current ), 1e-6f ); // 처음 그리는 프레임

    previous._arrValue[MaterialGlobal::Environment]._w = 1.5f;
    SW_EXPECT_NEAR( 1.5f, MaterialGlobals::selectPreviousEnvironmentTime( previous, current ), 1e-6f );

    current._arrValue[MaterialGlobal::Environment]._w = 0.25f; // 씬 교체로 시간이 0 부터 다시 흐른다
    SW_EXPECT_NEAR( 0.25f, MaterialGlobals::selectPreviousEnvironmentTime( previous, current ), 1e-6f );
}

/** @brief [MaterialParameterCollectionTest] 묶음 변형은 값을 이름으로 합친다 */
SW_TEST_CASE( MaterialParameterCollectionTest, VariantMergesByName )
{
    test::MapDataInheritanceSource source;
    source.add( "parent.matparams.xml", R"(<MaterialParameterCollectionDef><_listParameter>
        <MaterialParameterCollectionEntryDef _name="Tint" _value="1, 1, 1, 1" />
        <MaterialParameterCollectionEntryDef _name="Wind" _value="2, 0, 0, 0" />
    </_listParameter></MaterialParameterCollectionDef>)" );
    string                 flat;
    SW_REQUIRE_TRUE( DataInheritance::flatten( R"(<MaterialParameterCollectionDef _base="parent.matparams.xml"><_listParameter>
        <MaterialParameterCollectionEntryDef _name="Tint" _value="1, 0, 0, 1" />
    </_listParameter></MaterialParameterCollectionDef>)",
                                               "child", DataInheritanceSchema::makeFromType( *MaterialParameterCollectionDef::StaticType() ), source, flat ) );
    MaterialParameterCollectionDef desc;
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( &desc, *MaterialParameterCollectionDef::StaticType(), flat ).isRead() );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( desc._listParameter.size() ) );
    SW_EXPECT_NEAR( 0.0f, desc._listParameter[0]._value._y, 0.0f );
    SW_EXPECT_NEAR( 2.0f, desc._listParameter[1]._value._x, 0.0f );
}

/** @brief [MaterialParameterCollectionTest] 머티리얼 프로퍼티의 묶음 칸을 읽는다 */
SW_TEST_CASE( MaterialParameterCollectionTest, MaterialPropertyReadsTheBinding )
{
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( R"(<item name="_color" type="Color" defaultValue="1 1 1 1" collection="game/x.matparams.xml" collectionParameter="Tint" />)" ) );
    MaterialProperty property;
    SW_REQUIRE_TRUE( MaterialXMLTestAccess::parsePropertyNode( doc.getRoot(), property ) );
    SW_EXPECT_EQUAL( string( "game/x.matparams.xml" ), property._collectionPath );
    SW_EXPECT_EQUAL( string( "Tint" ), property._collectionParameter );
}

/**
 * @brief [MaterialParameterCollectionTest] 머티리얼을 글로 다시 읽어도(에디터 편집) 쥔 묶음을 물려받아 파일을 다시 읽지 않는다
 * @details 변이: 물려받지 않으면 묶음의 마지막 참조가 사라져 다음 맞추기가 게임 스레드에서 파일을 다시 읽는다.
 */
SW_TEST_CASE( MaterialParameterCollectionTest, TextReloadKeepsTheHeldCollection )
{
    static constexpr const utf8* kMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Held" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="1 1 1 1" collection="testproject/held.matparams.xml" collectionParameter="Tint"/>
 </_properties>
</MaterialDef>
)";
    const test::ScopedScratchDomain domain;
    const AssetID                   collectionID = test::ScopedScratchDomain::makeID( "held.matparams.xml" );
    SW_REQUIRE_EQUAL( string( "testproject/held.matparams.xml" ), string( collectionID.view() ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "held.matparams.xml" ), R"(<MaterialParameterCollectionDef><_listParameter>
        <MaterialParameterCollectionEntryDef _name="Tint" _value="1, 0, 0, 1" />
    </_listParameter></MaterialParameterCollectionDef>)" )
                         .has_value() );
    auto&                      cache    = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<AssetCache<MaterialParameterCollectionCachePolicy>>();
    const shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( kMaterial ) );
    (void)material->updateRenderBinding( MaterialRenderInputs::capture() ); // 첫 맞추기가 묶음을 읽어 쥔다
    SW_REQUIRE_TRUE( cache.findLive( collectionID ) != nullptr );

    SW_REQUIRE_TRUE( material->loadFromDetachedText( kMaterial ) );
    SW_EXPECT_TRUE( cache.findLive( collectionID ) != nullptr );
}

SW_TEST_FILE_END()
