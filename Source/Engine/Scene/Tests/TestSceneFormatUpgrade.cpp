// 씬 형식 판 올림(`SceneDocument::kAssetType._formatVersion`) — 판마다의 단계가 옛 글을 지금 칸으로 옮기는지 본다.
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Asset/AssetCookPath.h"
#include "Engine/Scene/SceneDocument.h"
#include "Engine/Serialization/XML/XMLDocument.h"

/**
 * @brief [SceneFormatUpgradeTest] 판 0 의 볼륨 모양 칸(`_shape` · `_halfExtents` · `_radius`)은 `<_volume>` 하나로 옮겨지고, 블렌드 반경은 컴포넌트에 남으며, 옛 앰비언트의 점은 반지름 0 의 구다.
 * @details 결함이면 옛 씬의 후처리 볼륨 · 리버브 존 · 앰비언트가 기본 모양(상자 5 m)으로 읽혀 화면 · 소리가 바뀐다.
 */
SW_TEST_CASE( SceneFormatUpgradeTest, OldShapeMovesIntoTheVolumeElement )
{
    static constexpr const utf8* kOld = R"(<Scene formatVersion="0" name="Old"><entities><entity id="1" name="Box"><GameObject _schemaVersion="0" _name="Box" _bActive="true"><_listComponent>)"
                                        R"(<PostProcessVolumeComponent _halfExtents="1,2,3" _radius="4" _blendRadius="2" _shape="Box"><_values _saturation="0" /></PostProcessVolumeComponent>)"
                                        R"(<AudioAmbientEmitterComponent _halfExtents="5,5,5" _radius="7" _shape="Point" />)"
                                        R"(</_listComponent></GameObject></entity></entities></Scene>)";
    sw::XMLDocument              doc;
    SW_REQUIRE_TRUE( doc.parse( kOld ) );
    const sw::XMLNode root = doc.getRoot( "Scene" );
    SW_REQUIRE_TRUE( root.isValid() );
    SW_REQUIRE_TRUE( sw::AssetXMLFormat::upgradeToCurrentXMLVersion( sw::SceneDocument::kAssetType, root ) );

    const sw::XMLNode listComponent = root.findChild( "entities" ).findChild( "entity" ).findChild( "GameObject" ).findChild( "_listComponent" );
    const sw::XMLNode volume        = listComponent.findChild( "PostProcessVolumeComponent" );
    SW_REQUIRE_TRUE( volume.isValid() );
    SW_EXPECT_FALSE( volume.hasAttribute( "_shape" ) );
    SW_EXPECT_FALSE( volume.hasAttribute( "_halfExtents" ) );
    SW_EXPECT_TRUE( volume.getAttributeText( "_blendRadius" ) == "2" );
    const sw::XMLNode volumeShape = volume.findChild( "_volume" );
    SW_REQUIRE_TRUE( volumeShape.isValid() );
    SW_EXPECT_TRUE( volumeShape.getAttributeText( "_kind" ) == "Box" );
    SW_EXPECT_TRUE( volumeShape.getAttributeText( "_halfExtents" ) == "1,2,3" );
    SW_EXPECT_TRUE( volumeShape.getAttributeText( "_radius" ) == "4" );
    SW_EXPECT_TRUE( volume.findChild( "_values" ).isValid() );

    const sw::XMLNode ambientShape = listComponent.findChild( "AudioAmbientEmitterComponent" ).findChild( "_volume" );
    SW_REQUIRE_TRUE( ambientShape.isValid() );
    SW_EXPECT_TRUE( ambientShape.getAttributeText( "_kind" ) == "Sphere" );
    SW_EXPECT_TRUE( ambientShape.getAttributeText( "_radius" ) == "0" );
}
