// XMLBinaryTest — 이진 쿠킹본: 글 문서와 같은 핸들로 같은 값을 읽고, 글로 되살리면 같은 문서이며, 깨진 바이트는 거절하고, 쓰기는 아무것도 바꾸지 않는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Compose/AssetComposition.h"
#include "Engine/Serialization/XML/XMLBinary.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Content/ScopedScratchDomain.h"

#include <cstring>

SW_TEST_FILE_BEGIN( TestXMLBinary )

using namespace sw;
using sw::test::ScopedScratchDomain;

namespace
{
    /** @brief 케이스 동안 덮어쓰기 층을 바꾸고 소멸자에서 되돌립니다. */
    class XMLBinaryTestLayers
    {
    public:
        explicit XMLBinaryTestLayers( const string& root )
            : _listPrevious{ engine::getSubsystem<AssetComposition>().getLayers() }
        {
            (void)engine::getSubsystem<AssetComposition>().setLayers( { root } );
        }
        ~XMLBinaryTestLayers()
        {
            (void)engine::getSubsystem<AssetComposition>().setLayers( _listPrevious );
            vector<string> listPending;
            engine::getSubsystem<AssetComposition>().takePendingReload( listPending );
        }
        XMLBinaryTestLayers( const XMLBinaryTestLayers& )            = delete;
        XMLBinaryTestLayers& operator=( const XMLBinaryTestLayers& ) = delete;

    private:
        vector<string> _listPrevious;
    };

    constexpr const utf8* kXMLBinaryTestText = R"(<!-- 주석은 담지 않는다 -->
<CropCatalog season="spring">
    <Crop id="turnip" days="4"><Note>a &lt;b&gt; &amp; c</Note></Crop>
    <Crop id="potato" days="12" empty=""/>
    <Rule/>
</CropCatalog>)";

    string_view viewBytes( const vector<uint8>& bytes )
    {
        return string_view( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
    }
} // namespace

/** @brief [XMLBinaryTest] 글 문서와 이진 쿠킹본을 같은 방법으로 읽으면 이름 · 속성 · 글 · 차례가 같다. 쓰기 함수는 쿠킹본을 바꾸지 않고, 다른 문서로 복사 · 글로 되살리기는 된다 */
SW_TEST_CASE( XMLBinaryTest, CookedDocumentReadsLikeTheText )
{
    XMLDocument text;
    SW_REQUIRE_TRUE( text.parse( kXMLBinaryTestText ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( XMLBinary::encode( text.getRoot(), bytes ) );
    SW_EXPECT_TRUE( XMLBinary::isBinary( viewBytes( bytes ) ) );
    SW_EXPECT_FALSE( XMLBinary::isBinary( kXMLBinaryTestText ) );

    XMLDocument cooked;
    SW_REQUIRE_TRUE( cooked.parse( viewBytes( bytes ), "cooked" ) );
    SW_EXPECT_TRUE( cooked.isCooked() && text.isCooked() == false );
    SW_EXPECT_FALSE( cooked.getRoot( "Other" ).isValid() );
    const XMLNode root = cooked.getRoot( "CropCatalog" );
    SW_REQUIRE_TRUE( root.isElement() );
    SW_EXPECT_EQUAL( string( "spring" ), string( root.getAttributeText( "season" ) ) );
    const XMLNode first = root.findChild( "Crop" );
    SW_EXPECT_EQUAL( string( "turnip" ), string( first.getAttributeText( "id" ) ) );
    ValidationContext context( "cooked" );
    optional<int32>   days;
    SW_EXPECT_TRUE( first.readAttribute( "days", Requirement::Required, days, context ) );
    SW_EXPECT_EQUAL( 4, days.value_or( 0 ) );
    SW_EXPECT_TRUE( context.getIssues().empty() );
    SW_EXPECT_EQUAL( string( "a <b> & c" ), string( first.findChildText( "Note" ) ) );
    const XMLNode second = first.findNextSibling( "Crop" );
    SW_EXPECT_EQUAL( string( "potato" ), string( second.getAttributeText( "id" ) ) );
    SW_EXPECT_TRUE( second.hasAttribute( "empty" ) && second.hasAttribute( "none" ) == false );
    SW_EXPECT_EQUAL( string( "Rule" ), string( second.findNextSibling().getName() ) );
    SW_EXPECT_FALSE( second.findNextSibling( "Crop" ).isValid() );
    uint32 attributeCount = 0;
    for ( XMLAttribute attribute = second.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
    {
        ++attributeCount;
    }
    SW_EXPECT_EQUAL( 3u, attributeCount );
    SW_EXPECT_FALSE( second.getSourceOffset().has_value() );

    root.setAttribute( "season", "winter" ); // 읽기 전용이다
    SW_EXPECT_FALSE( root.appendChild( "Crop" ).isValid() );
    SW_EXPECT_EQUAL( string( "spring" ), string( root.getAttributeText( "season" ) ) );

    string decoded;
    SW_REQUIRE_TRUE( XMLBinary::decodeText( viewBytes( bytes ), decoded ) );
    XMLDocument reread;
    SW_REQUIRE_TRUE( reread.parse( decoded ) );
    SW_EXPECT_EQUAL( text.getRoot().toString(), reread.getRoot().toString() );
    SW_EXPECT_EQUAL( text.getRoot().toString(), root.toString() );
    XMLDocument   target;
    const XMLNode copied = target.appendRoot( "Root" ).appendClone( first );
    SW_EXPECT_EQUAL( string( "a <b> & c" ), string( copied.findChildText( "Note" ) ) );

    // 합치기는 쿠킹본을 글로 되돌리지 않는다(층이 없을 때).
    string composedText;
    bool   bComposed = true;
    SW_EXPECT_TRUE( AssetComposer::compose( viewBytes( bytes ), "cooked", AssetComposeContext::forDocument(), composedText, bComposed ) );
    SW_EXPECT_FALSE( bComposed );
}

/** @brief [XMLBinaryTest] 이진 쿠킹본인 카탈로그에 층(모드 · DLC)이 행을 더한다 — 층 파일이 글이든 이진 쿠킹본이든 원본 행이 남고, 쿠킹본의 항목을 부모(`_base`)로 삼는다 */
SW_TEST_CASE( XMLBinaryTest, LayersAddRowsToACookedCatalog )
{
    const ScopedScratchDomain domain;
    const AssetID             id   = ScopedScratchDomain::makeID( "data/items.xml" );
    const string              root = ScopedScratchDomain::makeID( "layers/mod" ).str();
    (void)domain.makeDiskFolder( "data" );
    (void)domain.makeDiskFolder( "layers/mod/testproject/data" );
    const auto makeCooked = []( const utf8* pText )
    {
        XMLDocument   document;
        vector<uint8> bytes;
        SW_EXPECT_TRUE( document.parse( pText ) && XMLBinary::encode( document.getRoot(), bytes ) );
        return bytes;
    };
    const vector<uint8> baseBytes = makeCooked( R"(<ItemCatalog><Item id="a" name="n" category="C"/><Item id="b" name="m" category="D"/></ItemCatalog>)" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "data/items.xml" ), baseBytes.data(), baseBytes.size() ).has_value() );

    const AbsolutePath    layerPath  = domain.makeDiskPath( "layers/mod/testproject/data/items.xml" );
    constexpr const utf8* kLayerText = R"(<ItemCatalog _base="testproject/data/items.xml"><Item id="b" name="changed"/><Item id="c" _base="a" name="added"/></ItemCatalog>)";
    const vector<uint8>   layerBytes = makeCooked( R"(<ItemCatalog _base="testproject/data/items.xml"><Item id="b" name="changed"/><Item id="c" name="added" category="C"/></ItemCatalog>)" );
    const auto            expectRows = [&id]()
    {
        XMLDocument document;
        SW_REQUIRE_TRUE( document.loadAsset( id ) );
        uint32 rowCount = 0;
        for ( XMLNode item = document.getRoot( "ItemCatalog" ).findChild( "Item" ); item.isValid(); item = item.findNextSibling( "Item" ) )
        {
            const string_view itemID = item.getAttributeText( "id" );
            ++rowCount;
            SW_EXPECT_EQUAL( string( itemID == "a" ? "n" : ( itemID == "b" ? "changed" : "added" ) ), string( item.getAttributeText( "name" ) ) );
            SW_EXPECT_EQUAL( string( itemID == "b" ? "D" : "C" ), string( item.getAttributeText( "category" ) ) );
        }
        SW_EXPECT_EQUAL( 3u, rowCount );
    };
    SW_REQUIRE_TRUE( FileUtil::writeFile( layerPath, kLayerText ).has_value() );
    const XMLBinaryTestLayers layers( root );
    expectRows();
    SW_REQUIRE_TRUE( FileUtil::writeFile( layerPath, layerBytes.data(), layerBytes.size() ).has_value() );
    expectRows();
}

/** @brief [XMLBinaryTest] 상한보다 깊은 문서는 글도 이진 쿠킹본도 읽지 않는다 — 재귀로 도는 코드의 C 스택을 지킨다 */
SW_TEST_CASE( XMLBinaryTest, TooDeepDocumentsAreRefused )
{
    const auto makeNested = []( uint32 depth )
    {
        string text;
        for ( uint32 index = 0; index < depth; ++index )
        {
            text.append( "<a>" );
        }
        text.append( "x" );
        for ( uint32 index = 0; index < depth; ++index )
        {
            text.append( "</a>" );
        }
        return text;
    };
    XMLDocument limit;
    SW_REQUIRE_TRUE( limit.parse( makeNested( ReadLimits::kMaxDocumentDepth ) ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( XMLBinary::encode( limit.getRoot(), bytes ) );
    SW_EXPECT_TRUE( XMLBinary::validate( viewBytes( bytes ) ) );

    SW_EXPECT_LOG( "Xml.TooDeep" );
    XMLDocument deep;
    SW_EXPECT_FALSE( deep.parse( makeNested( ReadLimits::kMaxDocumentDepth + 1 ) ) );
    SW_EXPECT_FALSE( deep.getRoot().isValid() );

    // 쿠킹본은 글에서 만들 수 없는 깊이라 손으로 잇는다 — 앞 순서 레코드마다 다음 레코드가 첫 자식이다.
    const uint32          nodeCount = ReadLimits::kMaxDocumentDepth + 1;
    const XMLBinaryHeader header{ XMLBinary::kFormat._tag, XMLBinary::kFormat._version, nodeCount, 0, 2 };
    vector<uint8>         chain( sizeof( header ) + nodeCount * sizeof( XMLBinaryNode ) + header._stringBytes, uint8{ 0 } );
    std::memcpy( chain.data(), &header, sizeof( header ) );
    chain[chain.size() - 2] = 'a';
    for ( uint32 index = 0; index < nodeCount; ++index )
    {
        const size_t        offset = sizeof( header ) + index * sizeof( XMLBinaryNode );
        const XMLBinaryNode node{ static_cast<uint32>( offset ), 0, 1, XMLBinary::kNone, index + 1 < nodeCount ? index + 1 : XMLBinary::kNone, XMLBinary::kNone };
        std::memcpy( chain.data() + offset, &node, sizeof( node ) );
    }
    SW_EXPECT_FALSE( XMLBinary::validate( viewBytes( chain ) ) );
}

/**
 * @brief [XMLBinaryTest] 글 문서는 상한 바이트 · 원소와 속성 수까지 받고 넘으면 거절한다. 굽기는 상한을 넘는 나무를 굽지 않고, 쿠킹본 검사는 머리의 개수로 거절한다
 */
SW_TEST_CASE( XMLBinaryTest, OversizedDocumentsAreRefused )
{
    const auto makeFlat = []( uint64 nodeCount ) // 루트 하나와 속성 하나, 자식 `nodeCount - 2` 개
    {
        string text( "<r k=\"v\">" );
        for ( uint64 index = 2; index < nodeCount; ++index )
        {
            text.append( "<a/>" );
        }
        text.append( "</r>" );
        return text;
    };
    XMLDocument limit;
    SW_REQUIRE_TRUE( limit.parse( makeFlat( ReadLimits::kMaxDocumentNodeCount ) ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( XMLBinary::encode( limit.getRoot(), bytes ) );
    SW_EXPECT_TRUE( XMLBinary::validate( viewBytes( bytes ) ) );
    (void)limit.getRoot().appendChild( "a" );
    SW_EXPECT_FALSE( XMLBinary::encode( limit.getRoot(), bytes ) ); // 쓴 쿠킹본은 늘 읽힌다
    SW_EXPECT_TRUE( bytes.empty() );

    SW_EXPECT_LOG( "Xml.TooLarge" );
    XMLDocument many;
    SW_EXPECT_FALSE( many.parse( makeFlat( ReadLimits::kMaxDocumentNodeCount + 1 ) ) );
    SW_EXPECT_FALSE( many.getRoot().isValid() );

    string padded( "<r/>" );
    padded.append( static_cast<size_t>( ReadLimits::kMaxDocumentByteCount ) - padded.size(), ' ' );
    XMLDocument big;
    SW_EXPECT_TRUE( big.parse( padded ) );
    padded.push_back( ' ' );
    SW_EXPECT_FALSE( big.parse( padded, "big" ) );
    SW_EXPECT_TRUE( big.getRoot().isValid() ); // 실패한 다시 읽기는 쓰던 문서를 둔다

    // 원소 하나에 속성 `kMaxDocumentNodeCount` 개를 이은 쿠킹본: 레코드는 모두 맞아 개수 상한만 걸린다.
    const uint32          attributeCount = static_cast<uint32>( ReadLimits::kMaxDocumentNodeCount );
    const XMLBinaryHeader header{ XMLBinary::kFormat._tag, XMLBinary::kFormat._version, 1, attributeCount, 2 };
    const size_t          attributeBase = sizeof( header ) + sizeof( XMLBinaryNode );
    vector<uint8>         wide( attributeBase + size_t{ attributeCount } * sizeof( XMLBinaryAttribute ) + header._stringBytes, uint8{ 0 } );
    std::memcpy( wide.data(), &header, sizeof( header ) );
    const XMLBinaryNode node{ static_cast<uint32>( sizeof( header ) ), 0, 1, 0, XMLBinary::kNone, XMLBinary::kNone };
    std::memcpy( wide.data() + sizeof( header ), &node, sizeof( node ) );
    for ( uint32 index = 0; index < attributeCount; ++index )
    {
        const size_t             offset = attributeBase + size_t{ index } * sizeof( XMLBinaryAttribute );
        const XMLBinaryAttribute attribute{ static_cast<uint32>( offset ), 0, 1, index + 1 < attributeCount ? index + 1 : XMLBinary::kNone };
        std::memcpy( wide.data() + offset, &attribute, sizeof( attribute ) );
    }
    wide[wide.size() - 2] = 'r';
    SW_EXPECT_FALSE( XMLBinary::validate( viewBytes( wide ) ) );
    // 속성을 하나 덜 이으면 검사를 지난다. 위 거절이 개수 때문임을 보인다.
    const uint32          fewerCount = attributeCount - 1;
    const XMLBinaryHeader fewer{ header._magic, header._version, 1, fewerCount, 2 };
    vector<uint8>         trimmed( attributeBase + size_t{ fewerCount } * sizeof( XMLBinaryAttribute ) + fewer._stringBytes, uint8{ 0 } );
    std::memcpy( trimmed.data(), wide.data(), trimmed.size() - fewer._stringBytes );
    std::memcpy( trimmed.data(), &fewer, sizeof( fewer ) );
    const size_t             lastOffset = attributeBase + size_t{ fewerCount - 1 } * sizeof( XMLBinaryAttribute );
    const XMLBinaryAttribute last{ static_cast<uint32>( lastOffset ), 0, 1, XMLBinary::kNone };
    std::memcpy( trimmed.data() + lastOffset, &last, sizeof( last ) );
    trimmed[trimmed.size() - 2] = 'r';
    SW_EXPECT_TRUE( XMLBinary::validate( viewBytes( trimmed ) ) );
}

/** @brief [XMLBinaryTest] 잘린 바이트 · 범위 밖 번호 · 뒤로 도는 번호 · 다른 판은 거절한다 — 하나씩 뒤집은 바이트는 거절되거나 범위 안에서 읽힌다 */
SW_TEST_CASE( XMLBinaryTest, BrokenBytesAreRefused )
{
    XMLDocument text;
    SW_REQUIRE_TRUE( text.parse( kXMLBinaryTestText ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( XMLBinary::encode( text.getRoot(), bytes ) );

    vector<uint8> truncated( bytes.begin(), bytes.end() - 1 );
    SW_EXPECT_FALSE( XMLBinary::validate( viewBytes( truncated ) ) );
    vector<uint8> otherVersion = bytes;
    reinterpret_cast<XMLBinaryHeader*>( otherVersion.data() )->_version += 1;
    SW_EXPECT_FALSE( XMLBinary::validate( viewBytes( otherVersion ) ) );
    vector<uint8> loop                                                                       = bytes;
    reinterpret_cast<XMLBinaryNode*>( loop.data() + sizeof( XMLBinaryHeader ) )->_firstChild = 0; // 자기 자신
    SW_EXPECT_FALSE( XMLBinary::validate( viewBytes( loop ) ) );
    vector<uint8> outside                                                                 = bytes;
    reinterpret_cast<XMLBinaryNode*>( outside.data() + sizeof( XMLBinaryHeader ) )->_name = 0xFFFFFF;
    SW_EXPECT_FALSE( XMLBinary::validate( viewBytes( outside ) ) );
    SW_EXPECT_LOG( "Xml.CookedBroken" );
    XMLDocument document;
    SW_EXPECT_FALSE( document.parse( viewBytes( outside ), "broken" ) );
    SW_EXPECT_FALSE( document.getRoot().isValid() );

    for ( size_t index = 0; index < bytes.size(); ++index )
    {
        vector<uint8> flipped = bytes;
        flipped[index] ^= 0xFFu;
        string decoded;
        (void)XMLBinary::decodeText( viewBytes( flipped ), decoded ); // 거절하거나 범위 안을 읽는다(ASan 이 본다)
    }
}

SW_TEST_FILE_END()
