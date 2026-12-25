// ModelImportMaterial — 머티리얼 텍스처 칸이 하나도 말없이 비지 않는지: 툰(VRM 1.0 · 0.x) 칸 전부와 마스크 채널 묶기, PBR 의 발광 · 따로 둔 가림.
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Encoding/Base64Util.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetImportPathFilter.h"
#include "Editor/Common/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Common/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/ModelImport/ToonMaterialDef.h"
#include "Editor/Common/Asset/Texture/RawImageData.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModelImportTextureSlots )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 한 색 PNG 로 채운 glTF 를 읽고, 임포트가 쓴 머티리얼과 꺼낸 이미지를 되읽는 도우미입니다. */
    struct ModelImportTextureSlotsTestUtil
    {
        /** @brief 단색 이미지 하나입니다. */
        struct SolidImage
        {
            uint8  _red;
            uint8  _green;
            uint8  _blue;
            uint32 _size{ 2 };
        };

        /** @brief 읽은 glTF 입니다. cgltf 가 글을 가리키므로 글을 함께 든다. */
        struct ParsedGltf
        {
            string      _json;
            cgltf_data* _pData = nullptr;
            ~ParsedGltf() { cgltf_free( _pData ); }
        };

        static vector<uint8> makePNG( const SolidImage& image )
        {
            vector<uint8> rgba;
            for ( uint32 texel = 0; texel < image._size * image._size; ++texel )
            {
                for ( const uint8 value : { image._red, image._green, image._blue, uint8{ 255 } } )
                {
                    rgba.push_back( value );
                }
            }
            vector<uint8> png;
            ImageFileWriter::encodePNGRGBA8( rgba, image._size, image._size, png );
            return png;
        }

        /** @brief 이미지 i 를 텍스처 i 로 담은 glTF 를 읽습니다. @p materialText 는 `materials` 원소 하나, @p extensionText 는 루트 `extensions` 의 안쪽 글이다. */
        static bool parse( const vector<SolidImage>& listImage, string_view materialText, string_view extensionText, ParsedGltf& outParsed )
        {
            string images;
            string textures;
            for ( size_t index = 0; index < listImage.size(); ++index )
            {
                const vector<uint8> png = makePNG( listImage[index] );
                images.append( index == 0 ? "" : ", " ).append( R"({ "uri": "data:image/png;base64,)" ).append( Base64Util::encode( png.data(), png.size() ) ).append( R"(" })" );
                textures.append( index == 0 ? "" : ", " ).append( R"({ "source": )" ).append( to_string( static_cast<uint64>( index ) ) ).append( " }" );
            }
            outParsed._json = R"({ "asset": { "version": "2.0" }, "extensions": { )";
            outParsed._json.append( extensionText ).append( R"( }, "images": [ )" ).append( images ).append( R"( ], "textures": [ )" ).append( textures );
            outParsed._json.append( R"( ], "materials": [ )" ).append( materialText ).append( " ] }" );
            cgltf_options params{};
            return cgltf_parse( &params, outParsed._json.c_str(), outParsed._json.size(), &outParsed._pData ) == cgltf_result_success;
        }

        /** @brief 작업 도메인 아래 원본 트리 하나(`scratch/raw/<이름>/…` → 결과 `scratch/<이름>/…`)이고, 사라질 때 둘 다 지웁니다. */
        struct ScratchSource
        {
            AbsolutePath _rawFolder;
            AbsolutePath _outputFolder;

            explicit ScratchSource( string_view name )
                : _rawFolder{ AssetPaths::getScratchFolderPath().join( "raw" ).join( name ) }
                , _outputFolder{ AssetPaths::getScratchFolderPath().join( name ) }
            {
            }
            ~ScratchSource()
            {
                (void)FileUtil::removeFolder( _rawFolder );
                (void)FileUtil::removeFolder( _outputFolder );
            }
            ScratchSource( const ScratchSource& )            = delete;
            ScratchSource& operator=( const ScratchSource& ) = delete;

            AbsolutePath getSourcePath() const { return _rawFolder.join( "models/body.gltf" ); }
            AbsolutePath getSideFolder() const { return _outputFolder.join( "models/body" ); }
        };

        /** @brief 툰 머티리얼 하나짜리 원본을 임포트 차례(읽기 → 모으기 → 쓰기)대로 돌립니다. */
        static bool importToon( const ParsedGltf& parsed, const ScratchSource& scratch )
        {
            ModelImportResult result;
            if ( ModelImportMaterial::readToonMaterials( *parsed._pData, "body", result._listToonMaterial, result._listIgnoredMaterialKey ) == false || result._listToonMaterial.size() != 1 )
                return false;
            ModelImportSection section{};
            section._materialIndex = 0;
            section._fileStem      = "body";
            result._listSection.push_back( section );
            return ModelImportMaterial::collectSectionTextures( *parsed._pData, scratch.getSourcePath(), result ) &&
                   ModelImportMaterial::writeMaterialSections( editor::getSubsystem<AssetPaths>(), result, scratch.getSourcePath(), scratch.getSideFolder() );
        }

        /** @brief 슬롯 `body` 가 가리키는 공유 머티리얼의 글입니다. */
        static string readSharedMaterial( const ScratchSource& scratch, string_view fileStem )
        {
            const string sharedID = ModelImportMaterial::findSharedMaterial( scratch.getSideFolder(), fileStem );
            string       text;
            SW_EXPECT_TRUE( FileUtil::readTextFile( AssetPaths::joinContentPath( AssetPaths::getScratchFolderPath().getParent(), sharedID ), text ).has_value() );
            return text;
        }

        /** @brief 머티리얼 글에서 프로퍼티 @p name 의 속성입니다. 견본과 같아 적지 않았으면 빈 글입니다. */
        static string findAttribute( string_view materialText, string_view name, const utf8* pAttribute )
        {
            XMLDocument document;
            if ( document.parse( materialText ) == false )
                return {};
            for ( const XMLNode item : document.getRoot( "MaterialDef" ).findChild( "_properties" ).children( "item" ) )
            {
                if ( item.getAttributeText( "name" ) == name )
                    return string( item.getAttributeText( pAttribute ) );
            }
            return {};
        }

        /** @brief 머티리얼이 가리키는 산출물 @p assetPath 의 원본 이미지 자리입니다. 묶음 폴더 @p group 도 함께 본다. */
        static AbsolutePath findExtracted( const ScratchSource& scratch, string_view assetPath, string_view group )
        {
            string fileName{ PathUtil::removeExtension( PathUtil::getFileNamePart( assetPath ) ) };
            fileName.append( ".png" );
            return scratch._rawFolder.join( "textures/extracted" ).join( group ).join( fileName );
        }

        /** @brief 꺼낸 원본의 첫 텍셀이 기대한 색이고 `.meta` 가 쓰임 @p kind 를 선언하는지 봅니다. */
        static void expectExtracted( const AbsolutePath& imagePath, const SolidImage& expected, string_view kind )
        {
            RawImageData image;
            const bool   bRead = RawImageData::loadImage( imagePath, image );
            SW_EXPECT_TRUE( bRead );
            if ( bRead == false )
                return;
            SW_EXPECT_EQUAL( static_cast<int32>( expected._size ), image._width );
            SW_EXPECT_EQUAL( expected._red, image._bytes[0] );
            SW_EXPECT_EQUAL( expected._green, image._bytes[1] );
            SW_EXPECT_EQUAL( expected._blue, image._bytes[2] );
            AssetMeta meta;
            const bool bDeclared = AssetImportPathFilter::readSourceMeta( imagePath, meta ) && meta._listImportOverride.size() == 1;
            SW_EXPECT_TRUE( bDeclared );
            if ( bDeclared == false )
                return;
            string kindValue = "\"";
            kindValue.append( kind ).append( "\"" );
            SW_EXPECT_EQUAL( kindValue, meta._listImportOverride[0]._value );
        }

        static void expectTexel( const ModelImportTexture& texture, const SolidImage& expected )
        {
            RawImageData image;
            const bool   bRead = RawImageData::loadImageFromMemory( texture._bytes.data(), texture._bytes.size(), image );
            SW_EXPECT_TRUE( bRead );
            if ( bRead == false )
                return;
            SW_EXPECT_EQUAL( expected._red, image._bytes[0] );
            SW_EXPECT_EQUAL( expected._green, image._bytes[1] );
            SW_EXPECT_EQUAL( expected._blue, image._bytes[2] );
        }
    };
} // namespace

/**
 * @brief [ModelImportTextureSlotsTest] MToon 1.0 의 텍스처 칸 아홉이 모두 머티리얼에 오르고, 서로 다른 마스크 셋은 제 채널(r 시프트 · g 두께 · b UV)로 묶인 한 장이 된다
 * @details 음성 대조: 이미지 모으기가 칸을 손으로 나열하던 때는 노멀 · 림 · 마스크 칸이 경고 없이 비었다.
 */
SW_TEST_CASE( ModelImportTextureSlotsTest, Mtoon1FillsEverySlotAndPacksTheMasks )
{
    using Util = ModelImportTextureSlotsTestUtil;
    // 텍스처 번호 = 칸 번호. 두께 마스크만 크기가 달라 큰 쪽에 맞춘다.
    vector<Util::SolidImage> listImage;
    for ( const ToonTextureSlot slot : EnumRange<ToonTextureSlot>{} )
    {
        const uint8 base = static_cast<uint8>( ( static_cast<uint32>( slot ) + 1 ) * 10 );
        listImage.push_back( Util::SolidImage{ base, static_cast<uint8>( base + 1 ), static_cast<uint8>( base + 2 ), slot == ToonTextureSlot::OutlineWidth ? 4u : 2u } );
    }
    const Util::ScratchSource scratch( "toonslots1" );
    Util::ParsedGltf          parsed;
    const string_view materialText = R"({ "name": "Body", "emissiveFactor": [ 1, 1, 1 ], "emissiveTexture": { "index": 2 }, "normalTexture": { "index": 4 },
        "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } },
        "extensions": { "VRMC_materials_mtoon": { "specVersion": "1.0", "shadeMultiplyTexture": { "index": 1 }, "matcapTexture": { "index": 3 }, "rimMultiplyTexture": { "index": 5 },
            "shadingShiftTexture": { "index": 6, "scale": 0.5 }, "outlineWidthMultiplyTexture": { "index": 7 }, "uvAnimationMaskTexture": { "index": 8 } } } })";
    SW_REQUIRE_TRUE( Util::parse( listImage, materialText, "", parsed ) );
    SW_REQUIRE_TRUE( Util::importToon( parsed, scratch ) );

    const string           material = Util::readSharedMaterial( scratch, "body" );
    const Util::SolidImage packed{ 70, 81, 92, 4 };
    for ( const ToonTextureSlot slot : EnumRange<ToonTextureSlot>{} )
    {
        const ToonTextureSlotInfo& info = ToonTextureSlotInfo::get( slot );
        const string               path = Util::findAttribute( material, info._propertyName, "assetPath" );
        SW_REQUIRE_TRUE( path.empty() == false );
        if ( info.isMask() )
        {
            Util::expectExtracted( Util::findExtracted( scratch, path, "data" ), packed, "Data" );
            const float32 strength = slot == ToonTextureSlot::ShadingShift ? 0.5f : 1.0f;
            SW_EXPECT_EQUAL( ModelImportUtil::formatMaterialNumber( strength ), Util::findAttribute( material, info._maskStrengthName, "defaultValue" ) );
        }
        else if ( info._kind == TextureKind::Normal )
        {
            Util::expectExtracted( Util::findExtracted( scratch, path, "normal" ), listImage[static_cast<size_t>( slot )], "Normal" );
        }
        else
        {
            Util::expectExtracted( Util::findExtracted( scratch, path, ModelImportMaterial::kToonImageGroup ), listImage[static_cast<size_t>( slot )], "Color" );
        }
    }
}

/**
 * @brief [ModelImportTextureSlotsTest] 1.0 마스크 하나가 이미 제 채널에 있으면 원본 바이트를 그대로 쓰고, 없는 마스크의 세기는 0(견본 그대로)이다
 */
SW_TEST_CASE( ModelImportTextureSlotsTest, MaskAlreadyInItsChannelKeepsTheSourceBytes )
{
    using Util = ModelImportTextureSlotsTestUtil;
    const vector<Util::SolidImage> listImage{ Util::SolidImage{ 5, 60, 7 } };
    const Util::ScratchSource      scratch( "toonslotsplace" );
    Util::ParsedGltf               parsed;
    const string_view materialText = R"({ "name": "Body", "extensions": { "VRMC_materials_mtoon": { "specVersion": "1.0", "outlineWidthMultiplyTexture": { "index": 0 } } } })";
    SW_REQUIRE_TRUE( Util::parse( listImage, materialText, "", parsed ) );
    SW_REQUIRE_TRUE( Util::importToon( parsed, scratch ) );

    const string  material = Util::readSharedMaterial( scratch, "body" );
    const string  path     = Util::findAttribute( material, "_maskMap", "assetPath" );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( Util::findExtracted( scratch, path, "data" ), bytes ).has_value() );
    SW_EXPECT_TRUE( bytes == Util::makePNG( listImage[0] ) );
    SW_EXPECT_EQUAL( ModelImportUtil::formatMaterialNumber( 1.0f ), Util::findAttribute( material, "_outlineWidthMaskStrength", "defaultValue" ) );
    SW_EXPECT_TRUE( Util::findAttribute( material, "_shadingShiftTextureScale", "defaultValue" ).empty() );
    SW_EXPECT_TRUE( Util::findAttribute( material, "_uvAnimationMaskStrength", "defaultValue" ).empty() );
}

/**
 * @brief [ModelImportTextureSlotsTest] VRM 0.x 의 두께 · UV 마스크는 원본 r 채널에서 읽어 엔진 마스크의 g · b 로 옮기고, 노멀 · 림도 오른다
 */
SW_TEST_CASE( ModelImportTextureSlotsTest, Vrm0MasksMoveFromRedToTheirChannels )
{
    using Util = ModelImportTextureSlotsTestUtil;
    const vector<Util::SolidImage> listImage{ Util::SolidImage{ 200, 10, 20 }, Util::SolidImage{ 100, 30, 40 }, Util::SolidImage{ 128, 127, 255 }, Util::SolidImage{ 11, 12, 13 } };
    const Util::ScratchSource      scratch( "toonslots0" );
    Util::ParsedGltf               parsed;
    const string_view materialText = R"({ "name": "Body" })";
    const string_view extensionText = R"("VRM": { "materialProperties": [ { "name": "Body", "shader": "VRM/MToon", "floatProperties": {}, "vectorProperties": {},
        "textureProperties": { "_OutlineWidthTexture": 0, "_UvAnimMaskTexture": 1, "_BumpMap": 2, "_RimTexture": 3 } } ] })";
    SW_REQUIRE_TRUE( Util::parse( listImage, materialText, extensionText, parsed ) );
    SW_REQUIRE_TRUE( Util::importToon( parsed, scratch ) );

    const string material = Util::readSharedMaterial( scratch, "body" );
    RawImageData mask;
    SW_REQUIRE_TRUE( RawImageData::loadImage( Util::findExtracted( scratch, Util::findAttribute( material, "_maskMap", "assetPath" ), "data" ), mask ) );
    SW_EXPECT_EQUAL( uint8{ 200 }, mask._bytes[1] );
    SW_EXPECT_EQUAL( uint8{ 100 }, mask._bytes[2] );
    SW_EXPECT_TRUE( Util::findAttribute( material, "_shadingShiftTextureScale", "defaultValue" ).empty() ); // 0.x 에 없는 마스크는 세기 0
    Util::expectExtracted( Util::findExtracted( scratch, Util::findAttribute( material, "_normalMap", "assetPath" ), "normal" ), listImage[2], "Normal" );
    Util::expectExtracted( Util::findExtracted( scratch, Util::findAttribute( material, "_rimMultiplyMap", "assetPath" ), ModelImportMaterial::kToonImageGroup ), listImage[3], "Color" );
}

/**
 * @brief [ModelImportTextureSlotsTest] 파일에 없는 텍스처 번호는 빈 칸으로 넘어가지 않고 임포트가 실패한다
 */
SW_TEST_CASE( ModelImportTextureSlotsTest, TextureIndexOutsideTheFileFails )
{
    using Util = ModelImportTextureSlotsTestUtil;
    const Util::ScratchSource scratch( "toonslotsrange" );
    Util::ParsedGltf          parsed;
    const string_view materialText = R"({ "name": "Body", "extensions": { "VRMC_materials_mtoon": { "specVersion": "1.0", "rimMultiplyTexture": { "index": 5 } } } })";
    const vector<Util::SolidImage> listImage{ Util::SolidImage{ 1, 2, 3 } };
    SW_REQUIRE_TRUE( Util::parse( listImage, materialText, "", parsed ) );
    SW_EXPECT_LOG( "ModelImporter.ToonTextureOutOfRange" );
    SW_EXPECT_FALSE( Util::importToon( parsed, scratch ) );
}

/**
 * @brief [ModelImportTextureSlotsTest] glTF 발광(factor × strength × 텍스처)은 발광 표면 모델과 칸 셋이 되고, factor 가 0 이면 텍스처가 있어도 발광이 아니다
 */
SW_TEST_CASE( ModelImportTextureSlotsTest, PBREmissionReachesTheMaterial )
{
    using Util = ModelImportTextureSlotsTestUtil;
    const vector<Util::SolidImage> listImage{ Util::SolidImage{ 9, 8, 7 } };
    const Util::ScratchSource      scratch( "pbrslotsglow" );
    Util::ParsedGltf               parsed;
    const string_view materialText = R"({ "name": "Glow", "emissiveFactor": [ 1, 0.5, 0 ], "emissiveTexture": { "index": 0 }, "extensions": { "KHR_materials_emissive_strength": { "emissiveStrength": 4 } } })";
    SW_REQUIRE_TRUE( Util::parse( listImage, materialText, "", parsed ) );
    ModelImportResult result;
    SW_REQUIRE_TRUE( ModelImportMaterial::readPBRMaterial( *parsed._pData, scratch.getSourcePath(), result ) );
    SW_REQUIRE_TRUE( result._pbrMaterial._bPresent == SW_TRUE );
    SW_REQUIRE_TRUE( ModelImportMaterial::writePBRMaterial( editor::getSubsystem<AssetPaths>(), result, scratch.getSourcePath(), scratch.getSideFolder() ) );

    const string material = Util::readSharedMaterial( scratch, "glow" );
    SW_EXPECT_TRUE( StringUtil::contains( material, "surfaceModel=\"Emissive\"" ) );
    SW_EXPECT_EQUAL( ModelImportUtil::formatMaterialNumber( 4.0f ), Util::findAttribute( material, "_emissiveStrength", "defaultValue" ) );
    SW_EXPECT_EQUAL( ModelImportUtil::formatMaterialColor( float4{ 1.0f, 0.5f, 0.0f, 1.0f } ), Util::findAttribute( material, "_emissiveColor", "defaultValue" ) );
    Util::expectExtracted( Util::findExtracted( scratch, Util::findAttribute( material, "_emissiveMap", "assetPath" ), "color" ), listImage[0], "Color" );

    Util::ParsedGltf dark;
    const string_view darkText = R"({ "name": "Dark", "emissiveTexture": { "index": 0 }, "normalTexture": { "index": 0 } })";
    SW_REQUIRE_TRUE( Util::parse( listImage, darkText, "", dark ) );
    ModelImportResult darkResult;
    SW_REQUIRE_TRUE( ModelImportMaterial::readPBRMaterial( *dark._pData, scratch.getSourcePath(), darkResult ) );
    SW_EXPECT_TRUE( darkResult._pbrMaterial._bPresent == SW_TRUE ); // 기본색 텍스처가 없어도 노멀이 있으면 머티리얼이다
    SW_EXPECT_FALSE( darkResult._pbrMaterial.isEmissive() );
    SW_EXPECT_TRUE( darkResult._pbrMaterial._arrTexture[PBRTextureSlot::Emissive]._bytes.empty() );
    SW_EXPECT_FALSE( darkResult._pbrMaterial._arrTexture[PBRTextureSlot::Normal]._bytes.empty() );
}

/**
 * @brief [ModelImportTextureSlotsTest] 금속도 · 거칠기와 다른 이미지의 가림은 ORM 의 R 로 묶이고, 금속도 · 거칠기 텍스처가 없으면 그 채널은 1(255)이다
 */
SW_TEST_CASE( ModelImportTextureSlotsTest, SeparateOcclusionIsPackedIntoORM )
{
    using Util = ModelImportTextureSlotsTestUtil;
    const vector<Util::SolidImage> listImage{ Util::SolidImage{ 40, 41, 42 }, Util::SolidImage{ 50, 51, 52, 4 } };
    const Util::ScratchSource      scratch( "pbrslotsao" );
    Util::ParsedGltf               both;
    const string_view bothText = R"({ "name": "Both", "occlusionTexture": { "index": 0, "strength": 0.5 }, "pbrMetallicRoughness": { "metallicRoughnessTexture": { "index": 1 } } })";
    SW_REQUIRE_TRUE( Util::parse( listImage, bothText, "", both ) );
    ModelImportResult result;
    SW_REQUIRE_TRUE( ModelImportMaterial::readPBRMaterial( *both._pData, scratch.getSourcePath(), result ) );
    SW_EXPECT_NEAR( 0.5f, result._pbrMaterial._occlusionStrength, 1e-6f );
    Util::expectTexel( result._pbrMaterial._arrTexture[PBRTextureSlot::Orm], Util::SolidImage{ 40, 51, 52 } );

    Util::ParsedGltf alone;
    const string_view aloneText = R"({ "name": "Alone", "occlusionTexture": { "index": 0 } })";
    SW_REQUIRE_TRUE( Util::parse( listImage, aloneText, "", alone ) );
    ModelImportResult aloneResult;
    SW_REQUIRE_TRUE( ModelImportMaterial::readPBRMaterial( *alone._pData, scratch.getSourcePath(), aloneResult ) );
    Util::expectTexel( aloneResult._pbrMaterial._arrTexture[PBRTextureSlot::Orm], Util::SolidImage{ 40, 255, 255 } );
}

/**
 * @brief [ModelImportTextureSlotsTest] 다시 묶는 이미지는 텍스처 원본 폴더에 있어도 모델의 원본 해시에 섞인다. 묶은 그림은 텍스처 임포트가 따라가지 않는다
 */
SW_TEST_CASE( ModelImportTextureSlotsTest, SourceHashFollowsRepackedImages )
{
    const AbsolutePath root = test::makeScratchPath( "ModelImportTextureSlotsHash" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "Content/engine/raw/textures/ao.png" ), "one" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "Content/engine/raw/textures/mr.png" ), "one" ).has_value() );
    const string_view    json = R"({ "asset": { "version": "2.0" }, "images": [ { "uri": "../textures/ao.png" }, { "uri": "../textures/mr.png" } ], "textures": [ { "source": 0 }, { "source": 1 } ],
        "materials": [ { "occlusionTexture": { "index": 0 }, "pbrMetallicRoughness": { "metallicRoughnessTexture": { "index": 1 } } } ] })";
    const vector<uint8>  bytes( json.begin(), json.end() );
    const AbsolutePath   sourcePath = root.join( "Content/engine/raw/models/side.gltf" );
    vector<AbsolutePath> listInput;
    const uint64         before = ModelImportUtil::mixExternalFiles( sourcePath, bytes, 1, listInput );
    SW_EXPECT_EQUAL( size_t{ 2 }, listInput.size() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "Content/engine/raw/textures/ao.png" ), "two" ).has_value() );
    SW_EXPECT_TRUE( before != ModelImportUtil::mixExternalFiles( sourcePath, bytes, 1, listInput ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

SW_TEST_FILE_END()
