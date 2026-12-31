// 에셋 조건(`_when`) · 문맥 태그 · 덮어쓰기 층 · 합성 기록(nogpu). 태그는 프로세스 값이라 케이스마다 세우고 되돌린다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetRemap.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Behavior/ConditionRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Compose/AssetCompositionTestAccess.h"
#include "Unit/Engine/Data/Serialization/Compose/AssetRemapTestAccess.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"

#include <initializer_list>

SW_TEST_FILE_BEGIN( TestAssetConditions )

using namespace sw;
using sw::test::ScopedScratchDomain;

namespace
{
    struct XTestUtil
    {
        /** @brief 게임 상태를 묻는 조건 자리입니다. 에셋 조건은 이 조건을 부르지 못한다. */
        static float64 readGameState( const GameplayContext& /*context*/, const EmptyParams& /*args*/ ) { return 1.0; }

        static AssetTagSet makeTags( std::initializer_list<const utf8*> listTag )
        {
            AssetTagSet tags;
            for ( const utf8* pTag : listTag )
            {
                tags.add( pTag );
            }
            return tags;
        }

        /** @brief @p text 의 조건을 @p timing 까지 풉니다. 바뀌지 않았으면 원문입니다. 실패하면 빈 글입니다. */
        static string resolve( string_view text, AssetTagTiming timing, const AssetTagSet& tags )
        {
            string         outText;
            bool           bChanged = false;
            vector<string> listLoadTag;
            if ( AssetComposer::tryResolveConditions( text, "test", timing, tags, outText, bChanged, listLoadTag ) == false )
                return {};
            if ( bChanged == false )
                outText = string{ text };
            return outText;
        }

        /** @brief 루트 속성 @p pName 의 값입니다(없으면 빈 글). */
        static string readRootAttribute( string_view text, const utf8* pName )
        {
            XMLDocument doc;
            if ( doc.parse( text ) == false )
                return {};
            return string{ doc.getRoot().getAttributeText( pName ) };
        }

        /** @brief 루트 아래 이름이 @p pName 인 원소 수입니다. */
        static uint32 countChildren( string_view text, const utf8* pName )
        {
            XMLDocument doc;
            if ( doc.parse( text ) == false )
                return 0;
            return doc.getRoot().children( pName ).count();
        }

        /** @brief 층 시험의 규칙입니다 — `<Item name>` 목록 하나. */
        static DataInheritanceSchema makeListSchema()
        {
            DataInheritanceSchema schema{ "Doc" };
            DataInheritanceSchema items{ "Items" };
            items._keyAttribute = "name";
            schema._listChild.push_back( std::move( items ) );
            return schema;
        }
    };

    SW_CONDITION( assetTestGameState, EmptyParams, &XTestUtil::readGameState );
} // namespace

/** @brief [AssetTagsTest] 묻는 태그가 모두 쿠킹 축이면 쿠킹 조건이고, 로드 축이 하나라도 있으면 로드 조건이며 그 태그를 든다 */
SW_TEST_CASE( AssetTagsTest, TestTimingFollowsTheAxesItAsks )
{
    AssetTags::TagTest test;
    SW_REQUIRE_TRUE( AssetTags::compileTest( "platform.windows && !target.server", "test", test ) );
    SW_EXPECT_TRUE( test._timing == AssetTagTiming::Cook );
    SW_EXPECT_TRUE( test._listLoadTag.empty() );

    SW_REQUIRE_TRUE( AssetTags::compileTest( "quality.low || platform.linux", "test", test ) );
    SW_EXPECT_TRUE( test._timing == AssetTagTiming::Load );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), test._listLoadTag.size() );
    SW_EXPECT_EQUAL( string( "quality.low" ), test._listLoadTag[0] );
    SW_EXPECT_TRUE( test.evaluate( XTestUtil::makeTags( { "quality.low" } ) ) );
    SW_EXPECT_FALSE( test.evaluate( XTestUtil::makeTags( { "quality.high" } ) ) );
}

/** @brief [AssetTagsTest] 빈 식 · 모르는 축 · 닫힌 값 목록 밖의 값은 읽기 오류다 — 잘못 쓴 태그가 늘 거짓으로 지나가지 않는다 */
SW_TEST_CASE( AssetTagsTest, InvalidTestsAreLoadErrors )
{
    AssetTags::TagTest test;
    SW_EXPECT_LOG( "AssetCondition.Invalid" );
    SW_EXPECT_FALSE( AssetTags::compileTest( "  ", "test", test ) );
    SW_EXPECT_LOG( "AssetCondition.Invalid2" );
    SW_EXPECT_LOG( "AssetTags.InvalidTag" ); // 축 · 값은 인자 칸(`AssetTagName`)이 읽을 때 거절한다
    SW_EXPECT_FALSE( AssetTags::compileTest( "colour.red", "test", test ) );
    SW_EXPECT_FALSE( AssetTags::compileTest( "platform.amiga", "test", test ) );
    SW_EXPECT_FALSE( AssetTags::compileTest( "assetTag(platform.amiga)", "test", test ) );
    // 게임 상태 조건은 이름 표(`ConditionNameResolver::only`)가 거절한다. 인자 없는 등록 이름도 그냥 이름이면 태그로 읽혀 축 대조에서 진다
    SW_EXPECT_FALSE( AssetTags::compileTest( "platform.windows && assetTestGameState()", "test", test ) );
    SW_EXPECT_FALSE( AssetTags::compileTest( "assetTestGameState", "test", test ) );
}

/** @brief [AssetTagsTest] 값 하나 축은 값을 바꾸고, 여러 값 축은 켜고 끈다. 틀린 축 · 값은 오류이고 값을 바꾸지 않는다 */
SW_TEST_CASE( AssetTagsTest, SettersKeepAxisArity )
{
    const test::ScopedAssetTags scope{ AssetTagSet{} };
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "quality", "low" ) );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "quality", "high" ) );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "quality.low" ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "quality.high" ) );

    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setTagActive( "layer", "Winter", true ) );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setTagActive( "layer", "Night", true ) );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setTagActive( "layer", "Winter", false ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "layer.Night" ) );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "layer.Winter" ) );

    // 더한 몫은 주인마다다 — 한 주인이 놓아도 남의 몫과 넣어 둔 값은 남고, 다른 축을 바꾸는 동안 몫이 넣어 둔 값으로 굳지 않는다.
    Subscription first  = engine::EngineScopeUtil::getSubsystem<AssetTags>().addAxisValues( "layer", vector<string>{ "Winter", "Storm" } );
    Subscription second = engine::EngineScopeUtil::getSubsystem<AssetTags>().addAxisValues( "layer", vector<string>{ "Winter" } );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "quality", "low" ) );
    first.reset();
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "layer.Winter" ) );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "layer.Storm" ) );
    second.reset();
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "layer.Winter" ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "layer.Night" ) );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "quality", "high" ) );

    SW_EXPECT_LOG( "AssetTags.WrongArity" );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "layer", "Winter" ) );
    SW_EXPECT_LOG( "AssetTags.InvalidValue" );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "platform", "amiga" ) );
    SW_EXPECT_LOG( "AssetTags.UnknownAxis" );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "colour", "red" ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "quality.high" ) );
}

/** @brief [AssetConditionTest] 참인 조건은 자기를 품은 원소의 속성을 적힌 차례로 바꾸고(나중이 이긴다), `_op="Remove"` 는 그 원소를 뺀다. 조건 원소는 결과에 남지 않는다 */
SW_TEST_CASE( AssetConditionTest, WhenSetsAttributesInOrderAndRemovesElements )
{
    constexpr const utf8* kText = R"(<Doc a="1">
        <_when _if="quality.low" a="2" />
        <_when _if="quality.low &amp;&amp; layer.Night" a="3" />
        <Item name="day"><_when _if="layer.Night" _op="Remove" /></Item>
        <Item name="always" />
    </Doc>)";

    const string low = XTestUtil::resolve( kText, AssetTagTiming::Load, XTestUtil::makeTags( { "quality.low" } ) );
    SW_EXPECT_EQUAL( string( "2" ), XTestUtil::readRootAttribute( low, "a" ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( 2 ), XTestUtil::countChildren( low, "Item" ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( 0 ), XTestUtil::countChildren( low, DataInheritance::kWhenElement ) );

    const string lowNight = XTestUtil::resolve( kText, AssetTagTiming::Load, XTestUtil::makeTags( { "quality.low", "layer.Night" } ) );
    SW_EXPECT_EQUAL( string( "3" ), XTestUtil::readRootAttribute( lowNight, "a" ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( 1 ), XTestUtil::countChildren( lowNight, "Item" ) );

    const string none = XTestUtil::resolve( kText, AssetTagTiming::Load, AssetTagSet{} );
    SW_EXPECT_EQUAL( string( "1" ), XTestUtil::readRootAttribute( none, "a" ) );
}

/**
 * @brief [AssetConditionTest] 팩 쿠킹은 쿠킹 축 조건만 풀고, 로드 축 조건과 그 뒤의 조건은 남긴다 — 쿠킹본을 런타임이 푼 결과는 소스를 바로 푼 결과와 같다
 * @details 차례를 지키는 규칙이 없으면 뒤의 쿠킹 축 조건이 앞의 로드 축 조건보다 먼저 얹혀 같은 칸의 값이 뒤집힌다(셋째 조건).
 */
SW_TEST_CASE( AssetConditionTest, CookedTextResolvesLikeTheSource )
{
    constexpr const utf8* kText = R"(<Doc a="0" b="0">
        <_when _if="platform.windows" a="w" />
        <_when _if="quality.low" a="q" b="q" />
        <_when _if="platform.windows" b="w" />
        <Item name="x"><_when _if="target.server" _op="Remove" /></Item>
    </Doc>)";

    const AssetTagSet arrTagSet[] = { XTestUtil::makeTags( { "platform.windows", "quality.low" } ), XTestUtil::makeTags( { "platform.windows" } ),
                                     XTestUtil::makeTags( { "platform.linux", "target.server", "quality.low" } ) };
    for ( const AssetTagSet& tags : arrTagSet )
    {
        const string cooked = XTestUtil::resolve( kText, AssetTagTiming::Cook, tags );
        SW_REQUIRE_FALSE( cooked.empty() );
        SW_EXPECT_EQUAL( static_cast<uint32>( 2 ), XTestUtil::countChildren( cooked, DataInheritance::kWhenElement ) ); // 로드 축 조건과 그 뒤 조건
        const string runtime = XTestUtil::resolve( cooked, AssetTagTiming::Load, tags );
        const string direct  = XTestUtil::resolve( kText, AssetTagTiming::Load, tags );
        SW_EXPECT_EQUAL( XTestUtil::readRootAttribute( direct, "a" ), XTestUtil::readRootAttribute( runtime, "a" ) );
        SW_EXPECT_EQUAL( XTestUtil::readRootAttribute( direct, "b" ), XTestUtil::readRootAttribute( runtime, "b" ) );
        SW_EXPECT_EQUAL( XTestUtil::countChildren( direct, "Item" ), XTestUtil::countChildren( runtime, "Item" ) );
    }
    // 쿠킹 축만 쓴 파일은 쿠킹본에 조건이 남지 않는다.
    const string cookOnly = XTestUtil::resolve( R"(<Doc a="0"><_when _if="platform.windows" a="w" /></Doc>)", AssetTagTiming::Cook, arrTagSet[0] );
    SW_EXPECT_EQUAL( static_cast<uint32>( 0 ), XTestUtil::countChildren( cookOnly, DataInheritance::kWhenElement ) );
    SW_EXPECT_EQUAL( string( "w" ), XTestUtil::readRootAttribute( cookOnly, "a" ) );
}

/** @brief [AssetConditionTest] 자식 원소를 품은 조건 · `_if` 없는 조건 · 아무것도 하지 않는 조건 · 루트를 빼는 조건은 읽기 오류다 */
SW_TEST_CASE( AssetConditionTest, MalformedConditionsAreLoadErrors )
{
    const AssetTagSet tags = XTestUtil::makeTags( { "quality.low" } );
    string            outText;
    bool              bChanged = false;
    vector<string>    listLoadTag;
    SW_EXPECT_LOG( "AssetCondition.WhenHasChildren" );
    SW_EXPECT_FALSE( AssetComposer::tryResolveConditions( R"(<Doc><_when _if="quality.low"><Item /></_when></Doc>)", "test", AssetTagTiming::Load, tags, outText, bChanged, listLoadTag ) );
    SW_EXPECT_LOG( "AssetCondition.NoTest" );
    SW_EXPECT_FALSE( AssetComposer::tryResolveConditions( R"(<Doc><_when a="1" /></Doc>)", "test", AssetTagTiming::Load, tags, outText, bChanged, listLoadTag ) );
    SW_EXPECT_LOG( "AssetCondition.DoesNothing" );
    SW_EXPECT_FALSE( AssetComposer::tryResolveConditions( R"(<Doc><_when _if="quality.low" /></Doc>)", "test", AssetTagTiming::Load, tags, outText, bChanged, listLoadTag ) );
    SW_EXPECT_LOG( "AssetCondition.RootRemoved" );
    SW_EXPECT_FALSE( AssetComposer::tryResolveConditions( R"(<Doc><_when _if="quality.low" _op="Remove" /></Doc>)", "test", AssetTagTiming::Load, tags, outText, bChanged, listLoadTag ) );
}

/**
 * @brief [AssetConditionTest] 부모와 자식이 같은 원소에 적은 조건은 쌓인다(자식이 적어도 부모의 조건이 남는다). 열쇠 목록 아래의 조건은 목록 원소로 세지 않는다. 차이 만들기는 자식이 더한 조건만 적는다
 */
SW_TEST_CASE( AssetConditionTest, ConditionsStackAcrossTheBaseChain )
{
    test::MapDataInheritanceSource source;
    source.add( "base.xml", R"(<Doc a="1"><_when _if="quality.low" a="2" /><Items><_when _if="quality.low" n="1" /><Item name="x" v="1" /></Items></Doc>)" );
    string flatText;
    SW_REQUIRE_TRUE( DataInheritance::flatten( R"(<Doc _base="base.xml"><_when _if="layer.Night" a="3" /><Items><Item name="y" v="2" /></Items></Doc>)", "child", XTestUtil::makeListSchema(),
                                               source, flatText ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( 2 ), XTestUtil::countChildren( flatText, DataInheritance::kWhenElement ) );
    const string night = XTestUtil::resolve( flatText, AssetTagTiming::Load, XTestUtil::makeTags( { "quality.low", "layer.Night" } ) );
    SW_EXPECT_EQUAL( string( "3" ), XTestUtil::readRootAttribute( night, "a" ) ); // 자식의 조건이 부모의 조건 뒤에 얹힌다

    string parentFlat;
    SW_REQUIRE_TRUE( DataInheritance::flatten( R"(<Doc _base="base.xml" />)", "parent", XTestUtil::makeListSchema(), source, parentFlat ) );
    string delta;
    SW_REQUIRE_TRUE( DataInheritance::tryMakeDelta( flatText, parentFlat, XTestUtil::makeListSchema(), "base.xml", delta ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( 1 ), XTestUtil::countChildren( delta, DataInheritance::kWhenElement ) );

    // 부모의 조건을 지운 결과는 쌓기로 적을 수 없다.
    SW_EXPECT_LOG( "DataInheritance.WhenDropped" );
    SW_EXPECT_FALSE( DataInheritance::tryMakeDelta( R"(<Doc a="1"><Items><Item name="x" v="1" /></Items></Doc>)", parentFlat, XTestUtil::makeListSchema(), "base.xml", delta ) );
}

/**
 * @brief [AssetLayerTest] 에셋 id 로 읽으면 층 파일 `<뿌리>/<id>` 가 원본을 부모로 삼아 얹히고, 층의 조건은 층의 차이에 얹힌다. 층을 바꾸면 그 에셋이 다시 읽을 목록에 오른다
 */
SW_TEST_CASE( AssetLayerTest, LayerFileLiesOverTheAsset )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "quality.low" } ) };
    const AssetID               id   = ScopedScratchDomain::makeID( "data/doc.xml" );
    const string                root = ScopedScratchDomain::makeID( "layers/night" ).str();
    // 층 파일 id 는 `<뿌리>/<id>` 다 — 도메인 폴더 안에서는 `layers/night/testproject/data/doc.xml`.
    SW_REQUIRE_EQUAL( ScopedScratchDomain::makeID( "layers/night/testproject/data/doc.xml" ).str(), AssetComposition::makeLayerAssetID( root, id.view() ) );
    (void)domain.makeDiskFolder( "layers/night/testproject/data" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "layers/night/testproject/data/doc.xml" ),
                                          R"(<Doc _base="testproject/data/doc.xml" a="layer"><_when _if="quality.low" b="low" /><Items><Item name="added" v="9" /></Items></Doc>)" )
                         .has_value() );
    constexpr const utf8* kText = R"(<Doc a="base" b="base"><Items><Item name="x" v="1" /></Items></Doc>)";

    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( { root } ) );
    string flatText;
    bool   bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forSchema( &XTestUtil::makeListSchema ).withAsset( id ).compose( kText, id.view(), flatText, bComposed ) );
    SW_REQUIRE_TRUE( bComposed );
    SW_EXPECT_EQUAL( string( "layer" ), XTestUtil::readRootAttribute( flatText, "a" ) );
    SW_EXPECT_EQUAL( string( "low" ), XTestUtil::readRootAttribute( flatText, "b" ) );
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( flatText ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( 2 ), doc.getRoot().findChild( "Items" ).children( "Item" ).count() );

    // 글로 읽으면(에셋 id 없음) 층을 얹지 않는다.
    SW_REQUIRE_TRUE( AssetComposer::forSchema( &XTestUtil::makeListSchema ).compose( kText, "text", flatText, bComposed ) );
    SW_EXPECT_FALSE( bComposed );

    // 층을 떼면 층을 얹었던 에셋을 다시 읽는다. 층이 기댄 로드 축 태그가 바뀌어도 다시 읽는다.
    vector<string> listPending;
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( {} ) );
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_EXPECT_TRUE( VectorUtil::contains( listPending, id.str() ) );
}

/** @brief [AssetLayerTest] 층은 다른 파일의 항목을 부모로 쓸 수 있지만 틀(`_abstract`)은 안 된다 - 배포본에는 틀이 없으므로 개발 실행도 같은 오류로 멈춘다 */
SW_TEST_CASE( AssetLayerTest, LayerCannotInheritAnAbstractEntryOfAnotherFile )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( {} ) };
    const AssetID               id   = ScopedScratchDomain::makeID( "data/items.xml" );
    const string                root = ScopedScratchDomain::makeID( "layers/night" ).str();
    (void)domain.makeDiskFolder( "data" ).str();
    (void)domain.makeDiskFolder( "layers/night/testproject/data" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "data/shared.xml" ),
                                          R"(<ItemCatalog><Item id="template" _abstract="true" name="T" /><Item id="real" _base="template" /></ItemCatalog>)" )
                         .has_value() );
    constexpr const utf8* kText = R"(<ItemCatalog><Item id="own" name="Own" /></ItemCatalog>)";
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( { root } ) );

    const AbsolutePath layerPath = domain.makeDiskPath( "layers/night/testproject/data/items.xml" );
    string             flatText;
    bool               bComposed = false;
    SW_REQUIRE_TRUE( FileUtil::writeFile( layerPath, R"(<ItemCatalog _base="testproject/data/items.xml"><Item id="added" _base="testproject/data/shared.xml#real" /></ItemCatalog>)" ).has_value() );
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( id ).compose( kText, id.view(), flatText, bComposed ) );
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( flatText ) );
    const XMLNode added = doc.getRoot().findChild( "Item" ).findNextSibling( "Item" );
    SW_REQUIRE_TRUE( added.isValid() );
    SW_EXPECT_EQUAL( string( "T" ), string( added.getAttributeText( "name" ) ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( layerPath, R"(<ItemCatalog _base="testproject/data/items.xml"><Item id="added" _base="testproject/data/shared.xml#template" /></ItemCatalog>)" ).has_value() );
    SW_EXPECT_LOG( "DataInheritance.BaseNotFound" );
    SW_EXPECT_LOG( "AssetLayer.NotMerged" );
    SW_EXPECT_FALSE( AssetComposer::forDocument().withAsset( id ).compose( kText, id.view(), flatText, bComposed ) );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( {} ) );
}

/** @brief [AssetCompositionTest] 로드 축 태그에 기댄 합성은 그 태그가 바뀔 때 다시 읽을 목록에 오르고, 접속 대조 목록에 든다. 기대지 않은 합성은 들지 않는다 */
SW_TEST_CASE( AssetCompositionTest, LoadTagDependentsAreReloadedAndDigested )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "region.us" } ) };
    const AssetID               dependent{ "testproject/data/dependent.xml" };
    const AssetID               plain{ "testproject/data/plain.xml" };
    string                      flatText;
    bool                        bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( dependent ).compose( R"(<Doc a="1"><_when _if="region.us" a="2" /></Doc>)", dependent.view(), flatText, bComposed ) );
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( plain ).compose( R"(<Doc a="1" />)", plain.view(), flatText, bComposed ) );

    vector<AssetDigestEntry> listEntry;
    uint64                   digestRevision{ 0 }; // 0 부터 모으면 지금 기록 모두다
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( digestRevision, listEntry );
    const bool bDependentListed = ContainerUtil::containsIf( listEntry, [&dependent]( const AssetDigestEntry& entry )
    { return entry._assetID == dependent.str(); } );
    const bool bPlainListed     = ContainerUtil::containsIf( listEntry, [&plain]( const AssetDigestEntry& entry )
    { return entry._assetID == plain.str(); } );
    SW_EXPECT_TRUE( bDependentListed );
    SW_EXPECT_FALSE( bPlainListed );

    vector<string> listPending;
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "region", "kr" ) );
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_EXPECT_TRUE( VectorUtil::contains( listPending, dependent.str() ) );
    SW_EXPECT_FALSE( VectorUtil::contains( listPending, plain.str() ) );
}

/** @brief [AssetRemapTest] 같은 id 의 줄은 위에서부터 보고 처음 참인 줄의 파일을 읽는다. 에셋 입구(읽기 · 있는지 묻기)가 한 번 바꾸고, 로드 축 태그가 바뀌면 그 id 를 다시 읽는다 */
SW_TEST_CASE( AssetRemapTest, ReadsTheFirstMatchingTarget )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "locale.ko" } ) };
    const AssetID               logo   = ScopedScratchDomain::makeID( "ui/logo.txt" );
    const AssetID               logoKo = ScopedScratchDomain::makeID( "ui/logo_ko.txt" );
    (void)domain.makeDiskFolder( "ui" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "ui/logo.txt" ), "base" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "ui/logo_ko.txt" ), "korean" ).has_value() );
    StringBuilder<constant::buffer::kMax512> table;
    table.appendFormat( "<AssetRemap>"
                        "<Remap id=\"%#\" when=\"locale.ja\" to=\"%#.ja\" />"
                        "<Remap id=\"%#\" when=\"locale.ko\" to=\"%#\" />"
                        "</AssetRemap>",
                        logo.str(), logo.str(), logo.str(), logoKo.str() );
    SW_REQUIRE_TRUE( AssetRemapTestAccess::loadFromDetachedText( table.view(), "test" ) );

    string text;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( logo, text ) );
    SW_EXPECT_EQUAL( string( "korean" ), text );
    SW_EXPECT_TRUE( AssetIO::hasAsset( logo ) );

    vector<string> listPending;
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "locale", "en" ) );
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_EXPECT_TRUE( VectorUtil::contains( listPending, logo.str() ) );
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( logo, text ) );
    SW_EXPECT_EQUAL( string( "base" ), text );
    AssetRemap::clear();
}

/** @brief [AssetRemapTest] 빠진 칸 · 자기 자신으로 바꾸기 · 바꾼 것을 또 바꾸기 · 틀린 조건은 표 읽기 오류이고 앞의 표가 남는다 */
SW_TEST_CASE( AssetRemapTest, MalformedTablesAreRejected )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( AssetRemapTestAccess::loadFromDetachedText( R"(<AssetRemap><Remap id="a" to="b" /></AssetRemap>)", "test" ) );
    SW_EXPECT_LOG( "AssetRemap.MissingField" );
    SW_EXPECT_FALSE( AssetRemapTestAccess::loadFromDetachedText( R"(<AssetRemap><Remap id="a" when="locale.ko" to="" /></AssetRemap>)", "test" ) );
    SW_EXPECT_LOG( "AssetRemap.SelfRemap" );
    SW_EXPECT_FALSE( AssetRemapTestAccess::loadFromDetachedText( R"(<AssetRemap><Remap id="a" when="locale.ko" to="a" /></AssetRemap>)", "test" ) );
    SW_EXPECT_LOG( "AssetRemap.Chained" );
    SW_EXPECT_FALSE( AssetRemapTestAccess::loadFromDetachedText( R"(<AssetRemap><Remap id="a" when="locale.ko" to="b" /><Remap id="b" when="locale.ko" to="c" /></AssetRemap>)", "test" ) );
    SW_EXPECT_LOG( "AssetCondition.Invalid2" );
    SW_EXPECT_LOG( "AssetTags.InvalidTag" );
    SW_EXPECT_FALSE( AssetRemapTestAccess::loadFromDetachedText( R"(<AssetRemap><Remap id="a" when="colour.red" to="b" /></AssetRemap>)", "test" ) );
    string remapped;
    SW_EXPECT_FALSE( AssetRemap::tryResolve( "a", remapped ) );
}

/** @brief [AssetCompositionTest] 품질 · 언어에만 기댄 합성은 플레이어끼리 달라도 되어 접속 대조에 오르지 않고, 함께 쓰는 축이나 층에 기대면 오른다. */
SW_TEST_CASE( AssetCompositionTest, PerClientAxesAreNotCompared )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "quality.low", "feature.night" } ) };
    const AssetID               localOnly{ "testproject/data/perclient-local.xml" };
    const AssetID               shared{ "testproject/data/perclient-shared.xml" };
    string                      flatText;
    bool                        bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( localOnly ).compose( R"(<Doc a="1"><_when _if="quality.low" a="2" /></Doc>)", localOnly.view(), flatText, bComposed ) );
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( shared ).compose( R"(<Doc a="1"><_when _if="feature.night" a="2" /></Doc>)", shared.view(), flatText, bComposed ) );
    vector<AssetDigestEntry> listEntry;
    uint64                   digestRevision{ 0 }; // 0 부터 모으면 지금 기록 모두다
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( digestRevision, listEntry );
    const auto hasEntry = [&listEntry]( const AssetID& assetID )
    {
        return ContainerUtil::containsIf( listEntry, [&assetID]( const AssetDigestEntry& entry )
        { return entry._assetID == assetID.str(); } );
    };
    SW_EXPECT_FALSE( hasEntry( localOnly ) );
    SW_EXPECT_TRUE( hasEntry( shared ) );
}

/** @brief [AssetCompositionTest] 접속 대조는 이 프로세스가 로드 축 · 층에 기대 합성한 에셋만 본다 — 같은 해시는 통과, 다른 해시는 어긋남, 모르는 id 는 대조하지 않는다 */
SW_TEST_CASE( AssetCompositionTest, DigestMismatchComparesOnlyKnownCompositions )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "region.us" } ) };
    const AssetID               id{ "testproject/data/digest.xml" };
    constexpr const utf8*       kText = R"(<Doc a="1"><_when _if="region.us" a="2" /></Doc>)";
    string                      flatText;
    bool                        bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( id ).compose( kText, id.view(), flatText, bComposed ) );
    SW_REQUIRE_TRUE( bComposed );

    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().isDigestMismatch( AssetDigestEntry{ id.str(), Hash::compute( string_view{ flatText }, TextCase::Exact ) } ) );
    // 상대가 품질 high 로 합성했다 — 같은 파일이 다른 값이다.
    const string highText = XTestUtil::resolve( kText, AssetTagTiming::Load, XTestUtil::makeTags( { "region.kr" } ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().isDigestMismatch( AssetDigestEntry{ id.str(), Hash::compute( string_view{ highText }, TextCase::Exact ) } ) );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().isDigestMismatch( AssetDigestEntry{ "testproject/data/never-composed.xml", 1 } ) );
}

/** @brief [AssetCompositionTest] 서버가 층 · 조건 없이 읽은 표도 대조한다 — 클라이언트만 층을 얹으면 서버 쪽에 기댄 것이 없어도 어긋남이다 */
SW_TEST_CASE( AssetCompositionTest, DigestComparesPlainCompositionsToo )
{
    const test::ScopedAssetTags scope{ AssetTagSet{} }; // 케이스가 남긴 합성 기록을 소멸자가 지운다
    const AssetID               id{ "testproject/data/digest-plain.xml" };
    string                      flatText;
    bool                        bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( id ).compose( R"(<Doc a="1" />)", id.view(), flatText, bComposed ) );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().isDigestMismatch( AssetDigestEntry{ id.str(), Hash::compute( string_view{ R"(<Doc a="1" />)" }, TextCase::Exact ) } ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().isDigestMismatch( AssetDigestEntry{ id.str(), Hash::compute( string_view{ R"(<Doc a="layer" />)" }, TextCase::Exact ) } ) );
}

/** @brief [AssetCompositionTest] 번호 뒤의 합성만 나온다 — 접속 뒤에 새로 읽은 에셋과 태그로 바뀐 결과가 서버에 간다. 기대지 않은 합성은 보낼 줄이 아니다 */
SW_TEST_CASE( AssetCompositionTest, ChangesSinceARevisionAreCollected )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "region.us" } ) };
    uint64                      revision = 0;
    vector<AssetDigestEntry>    listEntry;
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( revision, listEntry );
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( revision, listEntry );
    SW_EXPECT_TRUE( listEntry.empty() );

    const AssetID         varying{ "testproject/data/since-varying.xml" };
    const AssetID         plain{ "testproject/data/since-plain.xml" };
    constexpr const utf8* kText = R"(<Doc a="1"><_when _if="region.us" a="2" /></Doc>)";
    string                flatText;
    bool                  bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( varying ).compose( kText, varying.view(), flatText, bComposed ) );
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( plain ).compose( R"(<Doc a="1" />)", plain.view(), flatText, bComposed ) );
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( revision, listEntry );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listEntry.size() );
    SW_EXPECT_EQUAL( varying.str(), listEntry[0]._assetID );

    // 같은 결과로 다시 읽으면 보낼 것이 없다.
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( varying ).compose( kText, varying.view(), flatText, bComposed ) );
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( revision, listEntry );
    SW_EXPECT_TRUE( listEntry.empty() );

    // 태그가 바뀌어 다시 읽으면 새 해시가 나간다.
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "region", "kr" ) );
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( varying ).compose( kText, varying.view(), flatText, bComposed ) );
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( revision, listEntry );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listEntry.size() );
    SW_EXPECT_EQUAL( Hash::compute( string_view{ flatText }, TextCase::Exact ), listEntry[0]._hash );
}

/** @brief [AssetDigestComparerTest] 상대 줄이 먼저 오고 서버가 나중에 읽어도 만난다 — 접속 뒤에 합성한 에셋의 어긋남을 유예가 지난 뒤 알린다 */
SW_TEST_CASE( AssetDigestComparerTest, ServerReadingLaterStillCompares )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "quality.low" } ) };
    const AssetID               id{ "testproject/data/compare-later.xml" };
    AssetDigestComparer         comparer{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    SW_REQUIRE_TRUE( comparer.addPeerLine( 7, AssetDigestEntry{ id.str(), 12345u }, MonotonicNanoseconds{ 0 } ) ); // 서버는 아직 이 에셋을 읽지 않았다

    vector<AssetDigestComparer::Mismatch> listMismatch;
    comparer.update( MonotonicNanoseconds{ 1 }, Duration::fromNanoseconds( 100 ), listMismatch );
    SW_EXPECT_TRUE( listMismatch.empty() );

    string flatText;
    bool   bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( id ).compose( R"(<Doc a="1"><_when _if="quality.low" a="2" /></Doc>)", id.view(), flatText, bComposed ) );
    comparer.update( MonotonicNanoseconds{ 10 }, Duration::fromNanoseconds( 100 ), listMismatch );
    SW_EXPECT_TRUE( listMismatch.empty() ); // 유예 안이다
    comparer.update( MonotonicNanoseconds{ 110 }, Duration::fromNanoseconds( 100 ), listMismatch );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listMismatch.size() );
    SW_EXPECT_EQUAL( 7, listMismatch[0]._peer );
    SW_EXPECT_EQUAL( id.str(), listMismatch[0]._assetID );
}

/** @brief [AssetDigestComparerTest] 유예 안에 맞으면 끊지 않는다 — 복제되는 태그는 양쪽이 다른 프레임에 바뀐다. 닫힌 연결의 줄은 맞대지 않는다 */
SW_TEST_CASE( AssetDigestComparerTest, GraceHealsAndClosedPeersAreForgotten )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "quality.low" } ) };
    const AssetID               id{ "testproject/data/compare-grace.xml" };
    constexpr const utf8*       kText = R"(<Doc a="1"><_when _if="quality.low" a="2" /></Doc>)";
    string                      flatText;
    bool                        bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( id ).compose( kText, id.view(), flatText, bComposed ) );
    const uint64 lowHash = Hash::compute( string_view{ flatText }, TextCase::Exact );

    AssetDigestComparer comparer{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    SW_REQUIRE_TRUE( comparer.addPeerLine( 1, AssetDigestEntry{ id.str(), lowHash }, MonotonicNanoseconds{ 0 } ) );
    SW_REQUIRE_TRUE( comparer.addPeerLine( 2, AssetDigestEntry{ id.str(), lowHash }, MonotonicNanoseconds{ 0 } ) );
    vector<AssetDigestComparer::Mismatch> listMismatch;
    comparer.update( MonotonicNanoseconds{ 1 }, Duration::fromNanoseconds( 100 ), listMismatch );
    SW_EXPECT_TRUE( listMismatch.empty() );

    // 서버의 태그가 먼저 바뀌었다 — 두 연결 모두 잠깐 어긋난다.
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "quality", "high" ) );
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( id ).compose( kText, id.view(), flatText, bComposed ) );
    comparer.update( MonotonicNanoseconds{ 10 }, Duration::fromNanoseconds( 100 ), listMismatch );
    SW_EXPECT_TRUE( listMismatch.empty() );

    // 연결 1 은 유예 안에 따라왔고, 연결 2 는 닫혔다.
    SW_REQUIRE_TRUE( comparer.addPeerLine( 1, AssetDigestEntry{ id.str(), Hash::compute( string_view{ flatText }, TextCase::Exact ) }, MonotonicNanoseconds{ 20 } ) );
    comparer.removePeer( 2 );
    comparer.update( MonotonicNanoseconds{ 1000 }, Duration::fromNanoseconds( 100 ), listMismatch );
    SW_EXPECT_TRUE( listMismatch.empty() );
}

/** @brief [AssetDigestComparerTest] 상대 하나가 드는 줄 수에는 상한이 있다 — 신뢰 경계다. 같은 id 는 줄을 늘리지 않는다 */
SW_TEST_CASE( AssetDigestComparerTest, LinesPerPeerAreBounded )
{
    AssetDigestComparer comparer{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    for ( uint32 index = 0; index < AssetDigestComparer::kMaxLinesPerPeer; ++index )
    {
        StringBuilder<constant::buffer::kMax64> floodID;
        floodID.appendFormat( "testproject/flood/%#", index );
        SW_REQUIRE_TRUE( comparer.addPeerLine( 1, AssetDigestEntry{ floodID.toString(), 1u }, MonotonicNanoseconds{ 0 } ) );
    }
    SW_EXPECT_TRUE( comparer.addPeerLine( 1, AssetDigestEntry{ "testproject/flood/0", 2u }, MonotonicNanoseconds{ 0 } ) );
    SW_EXPECT_FALSE( comparer.addPeerLine( 1, AssetDigestEntry{ "testproject/flood/over", 1u }, MonotonicNanoseconds{ 0 } ) );
    SW_EXPECT_TRUE( comparer.addPeerLine( 2, AssetDigestEntry{ "testproject/flood/over", 1u }, MonotonicNanoseconds{ 0 } ) );
}

/**
 * @brief [AssetDigestComparerTest] 어긋난 줄은 상대 · id 순으로 나오고, 닫힌 상대의 줄만 빠진다
 * @details 줄 표가 해시 표라 훑는 순서가 실행마다 다르다. 끊는 순서 · 로그가 갈리지 않게 낸 순서를 고정한다.
 */
SW_TEST_CASE( AssetDigestComparerTest, MismatchesComeOutInPeerOrder )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "quality.low" } ) };
    const AssetID               first{ "testproject/data/order-a.xml" };
    const AssetID               second{ "testproject/data/order-b.xml" };
    constexpr const utf8*       kText = R"(<Doc a="1"><_when _if="quality.low" a="2" /></Doc>)";
    string                      flatText;
    bool                        bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( first ).compose( kText, first.view(), flatText, bComposed ) );
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( second ).compose( kText, second.view(), flatText, bComposed ) );

    AssetDigestComparer comparer{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    for ( const int32 peer : { 9, 3, 5 } )
    {
        SW_REQUIRE_TRUE( comparer.addPeerLine( peer, AssetDigestEntry{ second.str(), 1u }, MonotonicNanoseconds{ 0 } ) );
        SW_REQUIRE_TRUE( comparer.addPeerLine( peer, AssetDigestEntry{ first.str(), 1u }, MonotonicNanoseconds{ 0 } ) );
    }
    comparer.removePeer( 5 );
    vector<AssetDigestComparer::Mismatch> listMismatch;
    comparer.update( MonotonicNanoseconds{ 1000 }, Duration::fromNanoseconds( 100 ), listMismatch );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), listMismatch.size() );
    SW_EXPECT_EQUAL( 3, listMismatch[0]._peer );
    SW_EXPECT_EQUAL( first.str(), listMismatch[0]._assetID );
    SW_EXPECT_EQUAL( 3, listMismatch[1]._peer );
    SW_EXPECT_EQUAL( second.str(), listMismatch[1]._assetID );
    SW_EXPECT_EQUAL( 9, listMismatch[2]._peer );
    SW_EXPECT_EQUAL( 9, listMismatch[3]._peer );
}

/**
 * @brief [AssetCompositionTest] 읽는 도중 태그 · 층 · 교체 표가 바뀌면 그 읽기의 기록이 스스로 다시 읽을 목록에 오른다. 바뀐 뒤 시작한 읽기는 오르지 않는다
 * @details 변경 알림은 기록이 있는 에셋만 본다. 읽기가 시작에 태그를 잡고 끝에 기록하면 그 사이의 알림은 이 에셋을 보지 못해 낡은 결과가 캐시에 남았다.
 */
SW_TEST_CASE( AssetCompositionTest, ChangeDuringReadMarksTheReadStale )
{
    AssetComposition          composition;
    vector<string>            listReload;
    const AssetComposition::ReadGeneration tagRead = composition.beginRead();
    composition.notifyTagsChanged( vector<string>{ "region.kr" } );
    composition.record( tagRead, "data/tag.xml", vector<string>{ "region.us" }, false, "<Doc />" );
    composition.recordVariant( tagRead, "ui/variant.ui.xml", vector<string>{} );
    composition.recordRemap( tagRead, "ui/logo.dds", vector<string>{ "locale.ko" } );
    composition.takePendingReload( listReload );
    SW_EXPECT_TRUE( VectorUtil::contains( listReload, string( "data/tag.xml" ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listReload, string( "ui/variant.ui.xml" ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listReload, string( "ui/logo.dds" ) ) );

    const AssetComposition::ReadGeneration layerRead = composition.beginRead();
    AssetCompositionTestAccess::notifyLayersChanged( composition, vector<string>{} );
    composition.record( layerRead, "data/layer.xml", vector<string>{}, false, "<Doc />" );
    composition.takePendingReload( listReload );
    SW_EXPECT_TRUE( VectorUtil::contains( listReload, string( "data/layer.xml" ) ) );

    composition.record( composition.beginRead(), "data/fresh.xml", vector<string>{ "region.us" }, false, "<Doc />" );
    composition.takePendingReload( listReload );
    SW_EXPECT_TRUE( listReload.empty() );
}

/**
 * @brief [AssetRemapTest] 표를 바꾸거나 비우면 옛 표 · 새 표에 줄이 있는 id 가 다시 읽을 목록에 오르고, 옛 표가 물은 태그 의존은 버린다
 * @details 이미 읽은 에셋은 옛 표로 고른 파일을 쥐고 있다. 알리지 않으면 표를 바꿔도 캐시가 옛 파일을 들고, 비운 표의 태그가 바뀌어도 다시 읽었다.
 */
SW_TEST_CASE( AssetRemapTest, ChangingTheTableReloadsItsIDs )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "locale.ko" } ) };
    vector<string>              listPending;
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_REQUIRE_TRUE( AssetRemapTestAccess::loadFromDetachedText( R"(<AssetRemap><Remap id="testproject/ui/a.dds" when="locale.ko" to="testproject/ui/a_ko.dds" /></AssetRemap>)", "test" ) );
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_EXPECT_TRUE( VectorUtil::contains( listPending, string( "testproject/ui/a.dds" ) ) );

    AssetRemap::clear();
    engine::EngineScopeUtil::getSubsystem<AssetComposition>().takePendingReload( listPending );
    SW_EXPECT_TRUE( VectorUtil::contains( listPending, string( "testproject/ui/a.dds" ) ) );

    AssetComposition composition;
    composition.recordRemap( composition.beginRead(), "ui/logo.dds", vector<string>{ "locale.ko" } );
    composition.notifyRemapChanged( vector<string>{ "ui/logo.dds" } );
    composition.takePendingReload( listPending );
    SW_EXPECT_EQUAL( size_t( 1 ), listPending.size() );
    composition.notifyTagsChanged( vector<string>{ "locale.ko" } );
    composition.takePendingReload( listPending );
    SW_EXPECT_TRUE( listPending.empty() ); // 옛 표의 태그 의존은 버렸다
}

/**
 * @brief [AssetTagsTest] 두 스레드가 같은 축에 값을 켜도 서로의 값을 덮지 않는다
 * @details 넣어 둔 태그의 사본을 떠 밖에서 고쳐 다시 넣으면 겹친 쓰기의 앞 값이 사라졌다. 읽고 고치고 넣기는 한 잠금 안이다(`AssetTags::mutateStored`).
 */
SW_TEST_CASE( AssetTagsTest, ConcurrentWritesDoNotLoseUpdates )
{
    const test::ScopedAssetTags scope{ AssetTagSet{} };
    static constexpr uint32     kCountPerThread = 200;
    const auto                  turnOn          = []( const utf8* pPrefix )
    {
        for ( uint32 index = 0; index < kCountPerThread; ++index )
        {
            StringBuilder<constant::buffer::kMax64> value;
            value.appendFormat( "%#%#", pPrefix, index );
            (void)engine::EngineScopeUtil::getSubsystem<AssetTags>().setTagActive( "flag", value.view(), true );
        }
    };
    thread first{ ThreadTestAccess::getKey(), "TestWorker", [&turnOn]
    { turnOn( "a" ); } };
    thread second{ ThreadTestAccess::getKey(), "TestWorker", [&turnOn]
    { turnOn( "b" ); } };
    first.join();
    second.join();
    SW_EXPECT_EQUAL( static_cast<size_t>( kCountPerThread * 2 ), engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().getTags().size() );
}

/** @brief [AssetConditionTest] 바꿔 끼운 태그(미리보기 문맥)로 합치면 그 축의 변형을 고르고, 엔진 태그는 그대로이며 다시 읽기 · 접속 대조 기록에 남지 않는다 */
SW_TEST_CASE( AssetConditionTest, TagOverridePicksVariantWithoutTouchingEngineTags )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "screen.regular", "orientation.landscape" } ) };
    const AssetID               id{ "testproject/ui/override.ui.xml" };
    constexpr const utf8*       kText       = R"(<Doc a="wide"><_when _if="screen.compact" a="narrow" /></Doc>)";
    const AssetTagSet           tagOverride = XTestUtil::makeTags( { "screen.compact" } );
    string                      flatText;
    bool                        bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( id ).withTagOverride( tagOverride ).compose( kText, id.view(), flatText, bComposed ) );
    SW_REQUIRE_TRUE( bComposed );
    SW_EXPECT_TRUE( flatText.find( "narrow" ) != string::npos );

    const AssetTagSet engineTags = engine::EngineScopeUtil::getSubsystem<AssetTags>().capture();
    SW_EXPECT_TRUE( engineTags.contains( "screen.regular" ) );
    SW_EXPECT_FALSE( engineTags.contains( "screen.compact" ) );
    // 기록에 없으면 대조하지 않는다(어긋남 아님) — 바꿔 끼운 합성은 엔진 판의 기록이 아니다.
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().isDigestMismatch( AssetDigestEntry{ id.str(), 1u } ) );

    SW_REQUIRE_TRUE( AssetComposer::forDocument().withAsset( id ).compose( kText, id.view(), flatText, bComposed ) );
    SW_EXPECT_TRUE( flatText.find( "wide" ) != string::npos );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().isDigestMismatch( AssetDigestEntry{ id.str(), 1u } ) );
}

/** @brief [AssetTagsTest] 축 바꿔 끼우기는 그 축의 값만 바꾸고(`overrideAxes`), 엔진 값 넣기(`setAxisTags`)는 값 하나 축 · 닫힌 목록만 받는다 */
SW_TEST_CASE( AssetTagsTest, AxisOverrideReplacesOnlyItsAxes )
{
    const test::ScopedAssetTags scope{ XTestUtil::makeTags( { "screen.regular", "quality.low" } ) };
    const AssetTagSet           tags = engine::EngineScopeUtil::getSubsystem<AssetTags>().captureWith( XTestUtil::makeTags( { "screen.compact", "orientation.portrait" } ) );
    SW_EXPECT_TRUE( tags.contains( "screen.compact" ) );
    SW_EXPECT_FALSE( tags.contains( "screen.regular" ) );
    SW_EXPECT_TRUE( tags.contains( "orientation.portrait" ) );
    SW_EXPECT_TRUE( tags.contains( "quality.low" ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "screen.regular" ) );

    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisTags( XTestUtil::makeTags( { "screen.compact" } ) ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "screen.compact" ) );
    SW_EXPECT_LOG( "AssetTags.InvalidValue" );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisTags( XTestUtil::makeTags( { "screen.tiny" } ) ) );
    SW_EXPECT_LOG( "AssetTags.WrongArity" );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisTags( XTestUtil::makeTags( { "layer.night" } ) ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( "screen.compact" ) );
}

SW_TEST_FILE_END()
