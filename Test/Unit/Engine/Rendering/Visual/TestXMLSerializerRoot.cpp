// XMLSerializer 의 루트 검사 — 이름이 다른 루트는 어느 입구로도 읽히지 않고(`Xml.WrongRoot`), 부르는 쪽이 고른 요소는 이름과 상관없이 읽힌다(nogpu).
#include "pch.h"

#include "Engine/System/Config/ConfigReader.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestXMLSerializerRoot )

using namespace sw;

namespace
{
    constexpr string_view kSerializerWrongRootText = "<OtherType _refineHysteresis=\"0.5\" _skinnedBoundsScale=\"2\" />";
    constexpr string_view kSerializerRightRootText = "<MeshLODSettings _refineHysteresis=\"0.5\" _skinnedBoundsScale=\"2\" _maxErrorPixels=\"1\" _referenceViewHeight=\"1080\" />";
} // namespace

/** @brief [XMLSerializerRootTest] 칸 이름이 다 맞아도 루트 이름이 다르면 읽지 않고 값을 건드리지 않는다 */
SW_TEST_CASE( XMLSerializerRootTest, WrongRootIsRefusedByEveryEntry )
{
    SW_EXPECT_LOG( "Xml.WrongRoot" );
    SW_EXPECT_LOG( "Serialization.NotRead" ); // 엄격한 입구(`deserialize` · 설정)는 어느 글인지를 더한다
    MeshLODSettings settings;

    SW_EXPECT_FALSE( XMLSerializer::deserialize( &settings, *MeshLODSettings::StaticType(), kSerializerWrongRootText ).isRead() );
    vector<SchemaOrphanValue> listOrphan;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &settings, *MeshLODSettings::StaticType(), kSerializerWrongRootText, SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::NotParsed );
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &settings, *MeshLODSettings::StaticType(), kSerializerWrongRootText, SerializeReadParams::versioned( 0, ReadStrictness::Soft ) )._result ==
                    SerializeReadResult::NotParsed );
    SW_EXPECT_FALSE( ConfigReader::readConfigXMLDocument( &settings, *MeshLODSettings::StaticType(), kSerializerWrongRootText, "wrong root" ) );
    SW_EXPECT_EQUAL( 0.0f, settings._refineHysteresis );
    SW_EXPECT_EQUAL( 0.0f, settings._skinnedBoundsScale );
}

/** @brief [XMLSerializerRootTest] 이름이 맞는 루트는 세 입구 모두 읽는다 */
SW_TEST_CASE( XMLSerializerRootTest, RightRootReads )
{
    MeshLODSettings fromStrict;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &fromStrict, *MeshLODSettings::StaticType(), kSerializerRightRootText ).isRead() );
    SW_EXPECT_EQUAL( 2.0f, fromStrict._skinnedBoundsScale );

    MeshLODSettings           fromSoft;
    vector<SchemaOrphanValue> listOrphan;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &fromSoft, *MeshLODSettings::StaticType(), kSerializerRightRootText, SerializeReadParams::soft( listOrphan ) ).isRead() );
    SW_EXPECT_EQUAL( 0.5f, fromSoft._refineHysteresis );

    MeshLODSettings fromConfig;
    SW_EXPECT_TRUE( ConfigReader::readConfigXMLDocument( &fromConfig, *MeshLODSettings::StaticType(), kSerializerRightRootText, "right root" ) );
    SW_EXPECT_EQUAL( 2.0f, fromConfig._skinnedBoundsScale );
}

/** @brief [XMLSerializerRootTest] 부르는 쪽이 이름으로 고른 요소는 요소 이름이 타입 이름이 아니어도 읽는다(`<Engine>` 의 모양). 모르는 칸은 그대로 오류다 */
SW_TEST_CASE( XMLSerializerRootTest, ChosenElementReadsWhateverItsName )
{
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( "<Pack><Render _refineHysteresis=\"0.5\" _skinnedBoundsScale=\"2\" _maxErrorPixels=\"1\" _referenceViewHeight=\"1080\" /><Typo _refineHysteresi=\"1\" _skinnedBoundsScale=\"2\" _maxErrorPixels=\"1\" _referenceViewHeight=\"1080\" /></Pack>" ) );
    const XMLNode root = document.getRoot( "Pack" );

    MeshLODSettings settings;
    SW_EXPECT_TRUE( ConfigReader::readConfigXMLElement( &settings, *MeshLODSettings::StaticType(), root.findChild( "Render" ), "element" ) );
    SW_EXPECT_EQUAL( 0.5f, settings._refineHysteresis );

    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    MeshLODSettings typo;
    SW_EXPECT_FALSE( ConfigReader::readConfigXMLElement( &typo, *MeshLODSettings::StaticType(), root.findChild( "Typo" ), "typo" ) );

    vector<SchemaOrphanValue> listOrphan;
    MeshLODSettings           missing;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &missing, *MeshLODSettings::StaticType(), root.findChild( "NoSuchElement" ), SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::NotParsed );
}

SW_TEST_FILE_END()
