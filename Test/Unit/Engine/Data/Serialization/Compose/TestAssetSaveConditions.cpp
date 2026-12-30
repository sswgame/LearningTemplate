// 저장이 에셋 조건(`_when`)을 지키는가(nogpu). 편집기 사본은 지금 태그로 푼 값을 들고, 저장 입구가 있던 파일의 조건을 되돌린다.
#include "pch.h"

#define SW_TEST_INTERNAL

#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Compose/AssetCompositionTestAccess.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAssetSaveConditions )

using namespace sw;

namespace
{
    /** @struct AssetComposerTestAccess @brief `AssetComposer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetComposerTestAccess
    {
        static constexpr const utf8* kRestoreConditions = "restoreConditions";

        static bool restoreConditions( const AssetComposer::SaveText& savedText, string_view sourceText, string_view id, const AssetTagSet& tags, string& outText ) { return test::ReflectedMethod<bool( const AssetComposer::SaveText&, string_view, string_view, const AssetTagSet&, string& )>::callStatic<AssetComposer>( kRestoreConditions, savedText, sourceText, id, tags, outText ); }
    };
} // namespace

using sw::test::ScopedScratchDomain;

namespace
{
    struct XSaveConditionTestUtil
    {
        static AssetTagSet makeLow()
        {
            AssetTagSet tags;
            tags.add( "quality.low" );
            return tags;
        }

        static string restore( string_view savedText, string_view sourceText )
        {
            string outText;
            SW_EXPECT_TRUE( AssetComposerTestAccess::restoreConditions( AssetComposer::SaveText::makeComplete( savedText ), sourceText, "test", makeLow(), outText ) );
            return outText;
        }

        static string readAttribute( const XMLNode& node, const utf8* pName ) { return string( node.getAttributeText( pName ) ); }

        /** @brief 저장한 글을 지금 태그(low)로 다시 풀면 사본과 같은 값인지 볼 때 쓴다. */
        static string resolveLow( string_view text )
        {
            string         outText;
            bool           bChanged = false;
            vector<string> listLoadTag;
            SW_EXPECT_TRUE( AssetComposer::tryResolveConditions( text, "test", AssetTagTiming::Load, makeLow(), outText, bChanged, listLoadTag ) );
            return bChanged ? outText : string( text );
        }
    };
    using Util = XSaveConditionTestUtil;
} // namespace

/** @brief [AssetSaveConditionTest] 원본에 조건이 없으면 저장할 글 그대로다 */
SW_TEST_CASE( AssetSaveConditionTest, TextWithoutConditionsIsLeftAlone )
{
    constexpr const utf8* kSaved = R"(<Doc a="2" />)";
    SW_EXPECT_EQUAL( string( kSaved ), Util::restore( kSaved, R"(<Doc a="1" />)" ) );
    SW_EXPECT_EQUAL( string( kSaved ), Util::restore( kSaved, R"(<Doc note="_when in a value" a="1" />)" ) );
}

/** @brief [AssetSaveConditionTest] 참인 조건이 정한 칸을 그대로 두면 원본의 값이 돌아오고 조건이 남는다 — 지금 태그로 푼 값이 파일에 박히지 않는다 */
SW_TEST_CASE( AssetSaveConditionTest, UnchangedWinningValueRestoresTheBase )
{
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( Util::restore( R"(<Doc a="2" />)", R"(<Doc a="1"><_when _if="quality.low" a="2" /></Doc>)" ) ) );
    SW_EXPECT_EQUAL( string( "1" ), Util::readAttribute( doc.getRoot(), "a" ) );
    const XMLNode when = doc.getRoot().findChild( DataInheritance::kWhenElement );
    SW_REQUIRE_TRUE( when.isValid() );
    SW_EXPECT_EQUAL( string( "2" ), Util::readAttribute( when, "a" ) );
}

/** @brief [AssetSaveConditionTest] 참인 조건이 정한 칸의 편집은 그 조건의 값이다 — 같은 태그로 다시 읽으면 편집한 값이고, 다른 태그의 값은 그대로다 */
SW_TEST_CASE( AssetSaveConditionTest, EditOfAWinningValueGoesToTheCondition )
{
    const string restored = Util::restore( R"(<Doc a="9" />)", R"(<Doc a="1"><_when _if="quality.low" a="2" /></Doc>)" );
    XMLDocument  doc;
    SW_REQUIRE_TRUE( doc.parse( restored ) );
    SW_EXPECT_EQUAL( string( "1" ), Util::readAttribute( doc.getRoot(), "a" ) );
    SW_EXPECT_EQUAL( string( "9" ), Util::readAttribute( doc.getRoot().findChild( DataInheritance::kWhenElement ), "a" ) );
    XMLDocument resolved;
    SW_REQUIRE_TRUE( resolved.parse( Util::resolveLow( restored ) ) );
    SW_EXPECT_EQUAL( string( "9" ), Util::readAttribute( resolved.getRoot(), "a" ) );
}

/** @brief [AssetSaveConditionTest] 거짓인 조건은 남고, 그 칸의 편집은 조건 밖 값이다. 조건과 상관없는 칸도 저장할 글이 맞다 */
SW_TEST_CASE( AssetSaveConditionTest, FalseConditionsStayAndBaseEditsApply )
{
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( Util::restore( R"(<Doc a="7" b="8" />)", R"(<Doc a="1" b="2"><_when _if="quality.high" a="5" /></Doc>)" ) ) );
    SW_EXPECT_EQUAL( string( "7" ), Util::readAttribute( doc.getRoot(), "a" ) );
    SW_EXPECT_EQUAL( string( "8" ), Util::readAttribute( doc.getRoot(), "b" ) );
    SW_EXPECT_EQUAL( string( "5" ), Util::readAttribute( doc.getRoot().findChild( DataInheritance::kWhenElement ), "a" ) );
}

/** @brief [AssetSaveConditionTest] 원소 짝은 값으로 찾는다 — 사본의 차례가 바뀌고 다른 원소가 더해져도 조건은 제 원소에 남는다 */
SW_TEST_CASE( AssetSaveConditionTest, ConditionsFollowTheirElements )
{
    constexpr const utf8* kSource = R"(<Doc><Item name="x" v="1"><_when _if="quality.high" v="5" /></Item><Item name="y" v="2" /></Doc>)";
    constexpr const utf8* kSaved  = R"(<Doc><Item name="new" v="0" /><Item name="y" v="3" /><Item name="x" v="4" /></Doc>)";
    XMLDocument           doc;
    SW_REQUIRE_TRUE( doc.parse( Util::restore( kSaved, kSource ) ) );
    uint32 itemCount = 0;
    for ( const XMLNode item : doc.getRoot().children( "Item" ) )
    {
        ++itemCount;
        const bool bHasWhen = item.findChild( DataInheritance::kWhenElement ).isValid();
        SW_EXPECT_EQUAL( item.getAttributeText( "name" ) == "x", bHasWhen );
    }
    SW_EXPECT_EQUAL( 3u, itemCount );
}

/** @brief [AssetSaveConditionTest] 참인 조건이 뺀 원소는 사본에 없어도 돌아온다 */
SW_TEST_CASE( AssetSaveConditionTest, RemovedElementsComeBack )
{
    const string restored = Util::restore( R"(<Doc><Item name="y" /></Doc>)", R"(<Doc><Item name="x"><_when _if="quality.low" _op="Remove" /></Item><Item name="y" /></Doc>)" );
    XMLDocument  doc;
    SW_REQUIRE_TRUE( doc.parse( restored ) );
    const XMLNode first = doc.getRoot().findChild( "Item" );
    SW_REQUIRE_TRUE( first.isValid() );
    SW_EXPECT_EQUAL( string( "x" ), Util::readAttribute( first, "name" ) ); // 원본의 차례다
    SW_EXPECT_TRUE( first.findNextSibling( "Item" ).isValid() );
    SW_EXPECT_TRUE( Util::resolveLow( restored ).find( "\"x\"" ) == string::npos );
}

/** @brief [AssetSaveConditionTest] 사본에서 지운 목록 원소의 조건은 함께 사라진다. 차이 저장은 부모와 같아 빠진 원소일 수 있어 남긴다 */
SW_TEST_CASE( AssetSaveConditionTest, UnpairedElementsDependOnTheShape )
{
    constexpr const utf8* kSource = R"(<Doc><Item name="x"><_when _if="quality.high" v="1" /></Item><Item name="y" /></Doc>)";
    SW_EXPECT_TRUE( Util::restore( R"(<Doc><Item name="y" /></Doc>)", kSource ).find( "\"x\"" ) == string::npos );
    constexpr const utf8* kDeltaSource = R"(<Doc _base="p.xml"><Item name="x"><_when _if="quality.high" v="1" /></Item></Doc>)";
    SW_EXPECT_TRUE( Util::restore( R"(<Doc _base="p.xml" />)", kDeltaSource ).find( "\"x\"" ) != string::npos );
    // 구조체 칸: 모든 값이 기본값이면 저장이 원소째 뺀다 - 조건은 남아야 한다.
    SW_EXPECT_TRUE( Util::restore( R"(<Doc />)", R"(<Doc><_occlusion><_when _if="quality.high" v="1" /></_occlusion></Doc>)" ).find( "_occlusion" ) != string::npos );
}

/** @brief [AssetSaveConditionTest] 조건 든 원소가 사본의 두 원소와 똑같이 닮으면 짐작하지 않고 저장을 거절한다 — 조건이 엉뚱한 원소에 붙으면 데이터가 조용히 틀어진다. */
SW_TEST_CASE( AssetSaveConditionTest, AmbiguousElementIsNotSaved )
{
    SW_EXPECT_LOG( "AssetCondition.SaveAmbiguousElement" );
    constexpr const utf8* kSource = R"(<Doc><item a="1"><_when _if="quality.low" a="2" /></item></Doc>)";
    constexpr const utf8* kSaved  = R"(<Doc><item a="1" b="x" /><item a="1" b="y" /></Doc>)";
    string                outText;
    SW_EXPECT_FALSE( AssetComposerTestAccess::restoreConditions( AssetComposer::SaveText::makeComplete( kSaved ), kSource, "test", XSaveConditionTestUtil::makeLow(), outText ) );
}

/** @brief [AssetSaveConditionTest] 원본의 조건이 틀리거나 사본의 루트가 다르면 쓰지 않는다 — 조건을 잃는 저장보다 실패가 낫다 */
SW_TEST_CASE( AssetSaveConditionTest, BrokenConditionsAndOtherRootsAreNotSaved )
{
    string outText;
    SW_EXPECT_LOG( "AssetCondition.SaveShapeChanged" );
    SW_EXPECT_FALSE( AssetComposerTestAccess::restoreConditions( AssetComposer::SaveText::makeComplete( "<Other />" ), R"(<Doc><_when _if="quality.low" a="1" /></Doc>)", "test", Util::makeLow(), outText ) );
    SW_EXPECT_LOG( "AssetCondition.NoTest" );
    SW_EXPECT_FALSE( AssetComposerTestAccess::restoreConditions( AssetComposer::SaveText::makeComplete( "<Doc />" ), R"(<Doc><_when a="1" /></Doc>)", "test", Util::makeLow(), outText ) );
}

/** @brief [AssetSaveConditionTest] 덮어쓰기 층을 얹어 읽은 에셋은 원본 자리에 쓰지 않는다 — 층 값이 원본에 박힌다 */
SW_TEST_CASE( AssetSaveConditionTest, LayeredAssetIsNotSavedOverTheOriginal )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ Util::makeLow() }; // 케이스가 얹은 층도 되돌린다
    (void)domain.makeDiskFolder( "layers/night/testproject" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "layers/night/testproject/doc.xml" ), R"(<Doc _base="testproject/doc.xml" a="layer" />)" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "doc.xml" ), R"(<Doc a="base" />)" ).has_value() );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( { ScopedScratchDomain::makeID( "layers/night" ).str() } ) );

    const AssetID id = ScopedScratchDomain::makeID( "doc.xml" );
    string        flatText;
    bool          bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::compose( R"(<Doc a="base" />)", id.view(), AssetComposeContext::forSchema( []()
    { return DataInheritanceSchema{ "Doc" }; } ).withAsset( id ),
                                             flatText, bComposed ) );
    SW_EXPECT_LOG( "AssetLayer.SaveWouldBake" );
    SW_EXPECT_FALSE( AssetComposer::saveText( domain.makeDiskPath( "doc.xml" ), AssetComposer::SaveText::makeComplete( flatText ) ) );
    string onDisk;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( domain.makeDiskPath( "doc.xml" ), onDisk ).has_value() );
    SW_EXPECT_TRUE( onDisk.find( "base" ) != string::npos );
}

/**
 * @brief [AssetSaveDeltaTest] `_base` 저장 한 벌이 폴더를 만들어 차이만 쓰고, 다시 읽어 다르면 쓰지 않고 있던 파일을 지키는지 검증
 */
SW_TEST_CASE( AssetSaveDeltaTest, WritesTheDeltaOnlyWhenItReadsBack )
{
    const ScopedScratchDomain   domain;
    const AbsolutePath          path = domain.makeDiskPath( "new/folder/child.xml" );
    const DataInheritanceSchema schema{ "Doc" };
    constexpr string_view       kParent = R"(<Doc a="1" b="2" />)";
    constexpr string_view       kFull   = R"(<Doc a="1" b="3" />)";

    SW_REQUIRE_TRUE( AssetComposer::saveDelta( path, kFull, kParent, schema, "parent.xml", [kFull]( const string& )
    { return string{ kFull }; } ) );
    string written;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, written ).has_value() );
    SW_EXPECT_TRUE( written.find( "_base" ) != string::npos );
    SW_EXPECT_TRUE( written.find( "a=" ) == string::npos ); // 부모와 같은 칸은 적지 않는다

    SW_EXPECT_LOG( "AssetSave.DeltaNotSaved" );
    SW_EXPECT_FALSE( AssetComposer::saveDelta( path, R"(<Doc a="1" />)", kParent, schema, "parent.xml", []( const string& )
    { return string{ "different" }; } ) );
    string kept;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, kept ).has_value() );
    SW_EXPECT_EQUAL( written, kept );
}

/**
 * @brief [AssetSaveConditionTest] 참인 조건이 정한 칸을 기본값으로 되돌린 편집도 그 조건의 값이다 — 저장할 글이 칸을 뺐으면 빼지 않은 짝의 값을 읽는다
 * @details 예전에는 칸이 빠진 글만 받아 "그대로" 와 가릴 수 없어 조건 값(2)이 남았다. 변이: 빼지 않은 짝을 보지 않으면 조건 값 단언이 진다.
 */
SW_TEST_CASE( AssetSaveConditionTest, ResetToDefaultGoesToTheCondition )
{
    string outText;
    SW_REQUIRE_TRUE( AssetComposerTestAccess::restoreConditions( AssetComposer::SaveText::makeWithComplete( R"(<Doc />)", R"(<Doc a="0" />)" ), R"(<Doc a="1"><_when _if="quality.low" a="2" /></Doc>)", "test",
                                                                 XSaveConditionTestUtil::makeLow(), outText ) );
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( outText ) );
    SW_EXPECT_EQUAL( string( "1" ), XSaveConditionTestUtil::readAttribute( doc.getRoot(), "a" ) ); // 조건 밖 값은 그대로
    SW_EXPECT_EQUAL( string( "0" ), XSaveConditionTestUtil::readAttribute( doc.getRoot().findChild( DataInheritance::kWhenElement ), "a" ) );

    // 칸을 뺀 글이 정말 "그대로" 였으면(빼지 않은 짝도 조건 값) 조건 값이 남는다.
    SW_REQUIRE_TRUE( AssetComposerTestAccess::restoreConditions( AssetComposer::SaveText::makeWithComplete( R"(<Doc />)", R"(<Doc a="2" />)" ), R"(<Doc a="1"><_when _if="quality.low" a="2" /></Doc>)", "test",
                                                                 XSaveConditionTestUtil::makeLow(), outText ) );
    SW_REQUIRE_TRUE( doc.parse( outText ) );
    SW_EXPECT_EQUAL( string( "2" ), XSaveConditionTestUtil::readAttribute( doc.getRoot().findChild( DataInheritance::kWhenElement ), "a" ) );
}

/**
 * @brief [AssetSaveConditionTest] 바꿔 끼운 태그로만 합친 변형도 그 태그가 바뀌면 다시 읽을 목록에 오르고, 합성 기록(접속 대조)에는 들지 않는다
 * @details 예전에는 변형을 아무 데도 적지 않아 변형만 읽은 에셋(미리보기만 연 화면)가 엔진 태그가 바뀌어도 다시 읽히지 않았다. 변이: `recordVariant` 를 비우면 첫 단언이 진다.
 */
SW_TEST_CASE( AssetSaveConditionTest, TagOverrideVariantIsReloadedWhenItsTagChanges )
{
    AssetComposition composition;
    composition.recordVariant( composition.beginRead(), "ui/menu.ui.xml", vector<string>{ "screen.phone" } );
    composition.notifyTagsChanged( vector<string>{ "screen.phone" } );
    vector<string> listReload;
    composition.takePendingReload( listReload );
    SW_EXPECT_EQUAL( size_t( 1 ), listReload.size() );
    vector<AssetDigestEntry> listDigest;
    uint64 digestRevision{ 0 }; // 0 부터 모으면 지금 기록 모두다
    composition.collectTagDependentChanges( digestRevision, listDigest );
    SW_EXPECT_TRUE( listDigest.empty() );
}

/**
 * @brief [AssetSaveConditionTest] 정체성 규칙을 받지 못한 합성 상태는 글을 쓰지 않고 오류를 남기며, 규칙을 받으면 쓴다. 기록을 비워도 규칙은 남는다
 * @details 음성 대조: 규칙 없이 글만 쓰는 폴백을 두면 파일 부재 단언이 지고, `clear` 가 규칙까지 비우면 마지막 저장이 진다.
 */
SW_TEST_CASE( AssetSaveConditionTest, TextIsNotWrittenWithoutIdentityRules )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "doc.xml" );
    AssetComposition   composition;
    SW_EXPECT_LOG( "AssetComposition.NoIdentityRules" );
    SW_EXPECT_FALSE( composition.writeAssetText( path, "<Doc />" ) );
    SW_EXPECT_FALSE( FileUtil::isRegularFile( path ) );

    AssetIdentityRules rules;
    rules._listSkipPattern = { "*" }; // 곁 `.meta` 를 만들지 않는 글만 본다
    composition.setIdentityRules( rules );
    AssetCompositionTestAccess::clear( composition );
    SW_REQUIRE_TRUE( composition.writeAssetText( path, "<Doc />" ) );
    string onDisk;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, onDisk ).has_value() );
    SW_EXPECT_EQUAL( string( "<Doc />" ), onDisk );
}

SW_TEST_FILE_END()
