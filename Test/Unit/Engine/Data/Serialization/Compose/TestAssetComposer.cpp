#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/Pack/AssetCookRootTestAccess.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"

SW_TEST_FILE_BEGIN( TestAssetComposer )

using namespace sw;

namespace
{
    struct AssetComposerTestUtil
    {
        /** @brief 두 규칙이 합치는 데 쓰는 칸(이름 · 열쇠 · 자식)이 같으면 true 입니다. 칸 순서는 보지 않습니다. */
        static bool isSameMergeRule( const DataInheritanceSchema& left, const DataInheritanceSchema& right )
        {
            if ( left._keyAttribute != right._keyAttribute || left._listChild.size() != right._listChild.size() )
                return false;
            for ( const DataInheritanceSchema& field : left._listChild )
            {
                const DataInheritanceSchema* pOther = right.findField( field._name );
                if ( pOther == nullptr || isSameMergeRule( field, *pOther ) == false )
                    return false;
            }
            return true;
        }
    };
} // namespace

/** @brief [AssetComposerTest] 얹을 차이가 없는 글은 어느 문맥에서도 그대로 지나간다 */
SW_TEST_CASE( AssetComposerTest, TextWithoutBaseIsLeftAlone )
{
    test::MapDataInheritanceSource source;
    string                  outText;
    bool                    bComposed = true;
    SW_REQUIRE_TRUE( AssetComposer::compose( "<Doc />", "a", AssetComposeContext::forDocument(), outText, bComposed ) );
    SW_EXPECT_FALSE( bComposed );
    SW_REQUIRE_TRUE( AssetComposer::compose( "not xml", "a", AssetComposeContext::forPackCook( source ), outText, bComposed ) );
    SW_EXPECT_FALSE( bComposed );
}

/** @brief [AssetComposerTest] 범용 문서 읽기는 카탈로그 표에 없는 루트의 `_base` 를 건드리지 않는다(프리팹처럼 자기 입구가 합치는 형식) */
SW_TEST_CASE( AssetComposerTest, DocumentReadLeavesUnlistedRootsToTheirReader )
{
    string outText;
    bool   bComposed = true;
    SW_REQUIRE_TRUE( AssetComposer::compose( R"(<Prefab _base="x.prefab.xml" />)", "a", AssetComposeContext::forDocument(), outText, bComposed ) );
    SW_EXPECT_FALSE( bComposed );
}

/** @brief [AssetComposerTest] 쿠킹에서 규칙을 찾지 못한 루트(리플렉션 형식도 등록한 형식도 아닌 것)는 오류로 멈춘다 */
SW_TEST_CASE( AssetComposerTest, CookStopsWhenNoRuleIsVisible )
{
    test::MapDataInheritanceSource source;
    source.add( "base.xml", "<NoSuchFormatAnywhere />" );
    string outText;
    bool   bComposed = false;
    SW_EXPECT_LOG( "DataInheritance.NoSchema" );
    SW_EXPECT_FALSE( AssetComposer::compose( R"(<NoSuchFormatAnywhere _base="base.xml" />)", "a", AssetComposeContext::forPackCook( source ), outText, bComposed ) );
}

/** @brief [AssetComposerTest] 규칙 표는 코드 뿌리라 배포 팩에 담긴다 — 표가 `Config/Dev` 에 있던 때는 배포 구성의 카탈로그 층이 표를 읽지 못해 오류로 멈췄다 */
SW_TEST_CASE( AssetComposerTest, RuleTableIsACookRootAsset )
{
    SW_EXPECT_TRUE( AssetCookRootTestAccess::hasRoot( DataCatalogInheritance::kTableAssetID ) );
    string text;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ DataCatalogInheritance::kTableAssetID }, text ) );
}

/**
 * @brief [AssetComposerTest] 선언에서 만든 규칙 표는 리플렉션에서 만든 규칙과 같다
 * @details 게이트를 두는 까닭: 쿠킹은 게임 · 키트 코드를 보지 못해 생성기(`inheritance_rule_table.py`)가 선언의 글에서 만든 표를 읽고, 상속 저장 · 층은 리플렉션에서 규칙을 만든다. 둘이 어긋나면
 *          쿠킹본만 다른 값이 되는데 형식으로 막을 수 없다. 이 실행 파일에 올라온 형식만 본다(`Test/` 의 형식은 표에 없다).
 */
SW_TEST_CASE( AssetComposerTest, DeclaredRulesMatchReflection )
{
    size_t compared = 0;
    engine::EngineScopeUtil::getSubsystem<TypeRegistry>().forEachType( [&compared]( const TypeInfo& typeInfo )
    {
        const optional<DataInheritanceSchema> declared = DataInheritanceSchema::findDeclared( typeInfo._name.c_str() );
        if ( declared.has_value() == false )
            return;
        ++compared;
        SW_EXPECT_TRUE_MSG( AssetComposerTestUtil::isSameMergeRule( *declared, DataInheritanceSchema::makeFromType( typeInfo ) ), typeInfo._name.c_str() );
    } );
    SW_EXPECT_TRUE( compared > 0 );

    // 손 표에 있던 문서 형식은 표에 남아 있다(빠지면 그 형식의 `_base` 파일이 쿠킹에서 멈춘다).
    for ( const utf8* pTypeName : { "AudioEventLibrary", "AudioGraphDef", "AudioMixerDef", "AudioMusicDef", "FacialRig", "FontCatalogDef", "KinematicVehicleSettings", "MaterialGraphDef",
                                    "MaterialParameterCollectionDef", "PhysicsAsset", "RenderPipelineDesc", "SpriteLibrary", "SurfaceTypeCatalog", "UIThemeCatalog", "VFXEffectDef", "ZoneBehaviorDef", "ZoneProfile" } )
    {
        SW_EXPECT_TRUE_MSG( DataInheritanceSchema::findDeclared( pTypeName ).has_value(), pTypeName );
    }
}

/** @brief [AssetComposerTest] 사슬은 위부터 모이고, 순환 · 없는 부모는 공통 오류다 */
SW_TEST_CASE( AssetComposerTest, ChainIsCollectedFromTheTop )
{
    test::MapDataInheritanceSource source;
    source.add( "top.xml", "<Top />" );
    source.add( "mid.xml", R"(<Mid _base="top.xml" />)" );
    source.add( "loop.xml", R"(<Mid _base="loop.xml" />)" );

    vector<DataInheritance::Layer> listLayer;
    SW_REQUIRE_TRUE( DataInheritance::collectChain( R"(<Leaf _base="mid.xml" />)", "leaf", source, listLayer ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listLayer.size() );
    SW_EXPECT_EQUAL( string( "top.xml" ), listLayer[0]._id );
    SW_EXPECT_EQUAL( string( "mid.xml" ), listLayer[1]._id );
    SW_EXPECT_EQUAL( string( "leaf" ), listLayer[2]._id );

    SW_EXPECT_LOG( "DataInheritance.Cycle" );
    SW_EXPECT_FALSE( DataInheritance::collectChain( R"(<Leaf _base="loop.xml" />)", "leaf", source, listLayer ) );
    SW_EXPECT_LOG( "DataInheritance.BaseNotFound" );
    SW_EXPECT_FALSE( DataInheritance::collectChain( R"(<Leaf _base="none.xml" />)", "leaf", source, listLayer ) );
}

SW_TEST_FILE_END()
