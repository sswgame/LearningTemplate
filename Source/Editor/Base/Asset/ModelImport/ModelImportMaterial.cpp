/**
 * @file ModelImportMaterial.cpp
 * @brief 모델 임포트의 VRM 툰 머티리얼 읽기 · 머티리얼 구간 표 만들기 · 구간 텍스처 모으기 · 구간 머티리얼 쓰기입니다.
 */
#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/pair.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Encoding/Base64Util.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetImportPathFilter.h"
#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/AssetSourceLocator.h"
#include "Editor/Base/Asset/ModelImport/ModelImportGeometry.h"
#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Asset/ModelImport/ToonMaterialDef.h"
#include "Editor/Base/Asset/Texture/RawImageData.h"
#include "Editor/Base/Asset/Texture/TextureImportConfig.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"

#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Material/MaterialXML.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @struct ModelImportMaterialInternal
         * @brief glTF PBR 텍스처 칸의 표와, 채널마다 다른 이미지에서 한 장을 묶는 도우미입니다.
         */
        struct ModelImportMaterialInternal
        {
            /** @brief PBR 텍스처 칸 하나의 원본 자리 · 견본 프로퍼티 · 쓰임입니다. 읽기 · 텍스처 머티리얼 판정 · 쓰기가 이 표 하나를 돈다. */
            struct PBRTextureSlotInfo
            {
                const cgltf_texture_view* ( *_pFindView )( const cgltf_material& material ); ///< 이 칸이 읽는 glTF 텍스처입니다. 값에 영향이 없는 칸이면 nullptr
                MaterialStandardProperty _property;
                TextureType              _type;
                string_view              _suffix; ///< 텍스처 파일 이름의 접미사
            };

            static const cgltf_texture_view* findAlbedoView( const cgltf_material& material ) { return &material.pbr_metallic_roughness.base_color_texture; }
            static const cgltf_texture_view* findNormalView( const cgltf_material& material ) { return &material.normal_texture; }
            static const cgltf_texture_view* findORMView( const cgltf_material& material ) { return &material.pbr_metallic_roughness.metallic_roughness_texture; }
            /** @brief 발광 텍스처는 emissiveFactor 에 곱하므로 factor 가 0(명세 기본값)이면 읽지 않는다. */
            static const cgltf_texture_view* findEmissiveView( const cgltf_material& material ) { return hasEmissiveFactor( material ) ? &material.emissive_texture : nullptr; }

            static bool hasEmissiveFactor( const cgltf_material& material )
            {
                return material.emissive_factor[0] > 0.0f || material.emissive_factor[1] > 0.0f || material.emissive_factor[2] > 0.0f;
            }

            /** @brief 칸 @p slot 이 읽는 glTF 텍스처입니다. 없으면 nullptr 입니다. */
            static const cgltf_texture* findTexture( const cgltf_material& material, PBRTextureSlot slot )
            {
                const cgltf_texture_view* const pView = getSlotInfo( slot )._pFindView( material );
                return pView != nullptr ? pView->texture : nullptr;
            }

            [[nodiscard]] static const PBRTextureSlotInfo& getSlotInfo( PBRTextureSlot slot );

            static const cgltf_image* getImage( const cgltf_texture* pTexture ) { return pTexture != nullptr ? pTexture->image : nullptr; }

            /**
             * @brief 가림 텍스처가 금속도 · 거칠기 텍스처와 다른 이미지면 true 입니다 — 엔진은 셋을 한 장(ORM)에서 읽으므로 임포터가 묶는다.
             * @details 출처: glTF 2.0 material.occlusionTexture(가림은 R)과 metallicRoughnessTexture(G · B)는 따로 둘 수 있다(https://github.com/KhronosGroup/glTF).
             */
            static bool needsORMPacking( const cgltf_material& material )
            {
                const cgltf_image* const pOcclusion = getImage( material.occlusion_texture.texture );
                return pOcclusion != nullptr && pOcclusion != getImage( material.pbr_metallic_roughness.metallic_roughness_texture.texture );
            }

            /** @brief 엔진 PBR 머티리얼에 대응이 없는 확장의 텍스처 칸을 알립니다. 그 칸이 말없이 비지 않게 한다. */
            static void warnUnreadTextures( const cgltf_material& material, const AbsolutePath& sourcePath, string_view materialName )
            {
                const pair<string_view, const cgltf_texture_view*> arrUnread[] = {
                    {           "pbrSpecularGlossiness.diffuseTexture",                 &material.pbr_specular_glossiness.diffuse_texture},
                    {"pbrSpecularGlossiness.specularGlossinessTexture",     &material.pbr_specular_glossiness.specular_glossiness_texture},
                    {                               "clearcoatTexture",                             &material.clearcoat.clearcoat_texture},
                    {                      "clearcoatRoughnessTexture",                   &material.clearcoat.clearcoat_roughness_texture},
                    {                         "clearcoatNormalTexture",                      &material.clearcoat.clearcoat_normal_texture},
                    {                            "transmissionTexture",                       &material.transmission.transmission_texture},
                    {                                "specularTexture",                               &material.specular.specular_texture},
                    {                           "specularColorTexture",                         &material.specular.specular_color_texture},
                    {                               "thicknessTexture",                                &material.volume.thickness_texture},
                    {                              "sheenColorTexture",                               &material.sheen.sheen_color_texture},
                    {                          "sheenRoughnessTexture",                           &material.sheen.sheen_roughness_texture},
                    {                             "iridescenceTexture",                         &material.iridescence.iridescence_texture},
                    {                    "iridescenceThicknessTexture",               &material.iridescence.iridescence_thickness_texture},
                    {                     "diffuseTransmissionTexture",       &material.diffuse_transmission.diffuse_transmission_texture},
                    {                "diffuseTransmissionColorTexture", &material.diffuse_transmission.diffuse_transmission_color_texture},
                    {                              "anisotropyTexture",                           &material.anisotropy.anisotropy_texture},
                };
                for ( const pair<string_view, const cgltf_texture_view*>& unread : arrUnread )
                {
                    if ( unread.second->texture != nullptr )
                        SW_LOG_WARNING_ID( "ModelImporter.GlTFTextureSlotNotImported", "glTF '%#': material '%#' uses %#, which the PBR material has no slot for - the texture is not imported", sourcePath.str(), materialName, unread.first );
                }
            }

            /** @brief 한 장에 묶는 채널 수(r · g · b)입니다. 툰 마스크와 ORM 이 같다. */
            static constexpr uint32 kPackedChannelCount = 3;
            static constexpr uint8  kFullChannel        = 255; ///< 채널 값 1(불투명 알파 · 곱해도 그대로인 거칠기 · 금속도)

            /** @brief 묶을 채널 하나의 원본입니다. 이미지가 없으면(nullptr) 그 채널은 채움 값이다. */
            struct ChannelSource
            {
                const ModelImportTexture* _pTexture;
                uint32                    _channel;
            };

            /**
             * @brief 채널 셋(r · g · b)의 원본을 한 장으로 묶습니다. 원본이 없으면 @p outTexture 는 비어 있습니다. 파일 이름(`_fileStem`)은 부르는 쪽이 정한다.
             * @details 모든 원본이 같은 이미지의 제자리 채널이면 그 바이트를 그대로 쓴다(다시 압축하지 않는다). 아니면 가장 큰 크기로 맞춰 채널을 옮긴 PNG 를 만든다.
             * @param fillValue 원본이 없는 채널의 값입니다. 빈 optional 이면 아무도 읽지 않는 채널이라 원본 이미지에 든 값을 둬도 된다.
             * @return 이미지를 풀지 못하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool packChannels( const ChannelSource ( &arrSource )[kPackedChannelCount], const optional<uint8>& fillValue, string_view sourcePath, ModelImportTexture& outTexture )
            {
                const ModelImportTexture* pFirst = nullptr;
                bool                      bInPlace{ true };
                for ( uint32 channel = 0; channel < kPackedChannelCount; ++channel )
                {
                    const ChannelSource& source = arrSource[channel];
                    if ( source._pTexture == nullptr )
                    {
                        bInPlace = bInPlace && fillValue.has_value() == false;
                        continue;
                    }
                    if ( pFirst == nullptr )
                        pFirst = source._pTexture;
                    bInPlace = bInPlace && source._channel == channel && ( source._pTexture == pFirst || source._pTexture->_bytes == pFirst->_bytes );
                }
                if ( pFirst == nullptr )
                    return true;
                if ( bInPlace )
                {
                    outTexture._extension  = pFirst->_extension;
                    outTexture._sourcePath = pFirst->_sourcePath;
                    outTexture._bytes      = pFirst->_bytes;
                    return true;
                }

                RawImageData arrImage[kPackedChannelCount];
                RawImageData packed;
                for ( uint32 channel = 0; channel < kPackedChannelCount; ++channel )
                {
                    const ModelImportTexture* const pTexture = arrSource[channel]._pTexture;
                    if ( pTexture == nullptr )
                        continue;
                    if ( RawImageData::loadImageFromMemory( pTexture->_bytes.data(), pTexture->_bytes.size(), arrImage[channel] ) == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.ChannelSourceUnreadable", "glTF '%#': image '%#' cannot be decoded to pack its channel into '%#'", sourcePath, pTexture->_fileStem, outTexture._fileStem );
                        return false;
                    }
                    packed._width  = MathUtil::max( packed._width, arrImage[channel]._width );
                    packed._height = MathUtil::max( packed._height, arrImage[channel]._height );
                }
                packed._sourceChannelCount = RawImageData::kChannelCount;
                packed._bytes.assign( static_cast<size_t>( packed._width ) * static_cast<size_t>( packed._height ) * RawImageData::kChannelCount, fillValue.value_or( uint8{ 0 } ) );
                for ( size_t index = RawImageData::kChannelCount - 1; index < packed._bytes.size(); index += RawImageData::kChannelCount )
                {
                    packed._bytes[index] = kFullChannel;
                }
                for ( uint32 channel = 0; channel < kPackedChannelCount; ++channel )
                {
                    const bool bPlaced = arrSource[channel]._pTexture == nullptr || packed.copyChannelFrom( arrImage[channel].makeResized( packed._width, packed._height ), arrSource[channel]._channel, channel );
                    SW_ASSERT( bPlaced );
                    if ( bPlaced == false )
                        return false;
                }
                outTexture._extension  = ".png";
                outTexture._sourcePath = string{};
                ImageFileWriter::encodePNGRGBA8( packed._bytes, static_cast<uint32>( packed._width ), static_cast<uint32>( packed._height ), outTexture._bytes );
                if ( outTexture._bytes.empty() )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ChannelPackFailed", "glTF '%#': the packed image '%#' (%#x%#) could not be encoded", sourcePath, outTexture._fileStem, packed._width, packed._height );
                    return false;
                }
                return true;
            }

            /** @brief 꺼낸 이미지 하나를 쓴 결과입니다(`writeImageSource`). */
            ENUM()
            enum class ImageWrite : uint8
            {
                Written,     ///< 이 자리에 이 이미지가 이 쓰임으로 있다
                TypeDiffers, ///< 같은 이미지가 다른 쓰임으로 이미 있다 — 다른 이름에 쓴다
                Failed,      ///< 이름이 겹쳤거나 쓰지 못했다(까닭은 로그)
            };

            /**
             * @brief 꺼낸 이미지 @p bytes 를 원본 @p rawPath 에 쓰고 쓰임 @p type 를 그 서술에 선언합니다. 임포트가 앞 판을 옮겨 두므로(`ModelImporter::importModel`) 자리에 있는 파일은 이번에 꺼낸 다른 이미지거나 손 텍스처다 — 바이트가 다르면 덮지 않고 진다.
             * @details 새 서술의 GUID 는 경로에서 만든다(`AssetImportPipeline::isExtractedSource` 의 표지). 있던 서술은 쓰임 칸만 맞추고 산출물 표 · 나머지 임포트 예외를 지킨다.
             */
            [[nodiscard]] static ImageWrite writeImageSource( const AbsolutePath& contentRoot, const AbsolutePath& rawPath, const vector<uint8>& bytes, TextureType type )
            {
                const string       sourceID = AssetPaths::toContentAssetID( contentRoot, rawPath.str() );
                const AbsolutePath metaPath = AssetMeta::makePath( rawPath );
                const bool         bExists  = FileUtil::isRegularFile( rawPath );
                const bool         bHasMeta = FileUtil::isRegularFile( metaPath );
                if ( AssetImportPipeline::isExtractedSourceTaken( contentRoot, rawPath, string_view{ reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() } ) )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ImageNameTaken", "The embedded image would overwrite '%#', which holds another image - rename one of the images in the source", sourceID.c_str() );
                    return ImageWrite::Failed;
                }
                if ( bExists == false && FileUtil::writeFile( rawPath, bytes.data(), bytes.size() ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedWriteImage", "Failed to write the embedded image %#", rawPath.c_str() );
                    return ImageWrite::Failed;
                }

                // 예외 값은 JSON 값 글이라 쓰임 이름을 따옴표로 두른다(`AssetImportOverride::_value`).
                StringBuilder<constant::buffer::kMax64> typeValue;
                typeValue.appendFormat( "\"%#\"", EnumNameCache::getEnumName( type ) );
                AssetImportOverride typeOverride;
                typeOverride._key   = string( TextureImportConfig::kTypeKey );
                typeOverride._value = typeValue.toString();
                if ( bHasMeta == false )
                    return AssetMeta::saveSidecar( rawPath, AssetGUID::fromName( sourceID ), { typeOverride } ) ? ImageWrite::Written : ImageWrite::Failed;

                string    metaText;
                AssetMeta meta;
                if ( FileUtil::readTextFile( metaPath, metaText ).has_value() == false || meta.parseXML( metaText, metaPath.str() ).has_value() == false )
                    return ImageWrite::Failed; // 읽기가 까닭을 남겼다
                AssetImportOverride* pDeclared = VectorUtil::findIf( meta._listImportOverride, []( const AssetImportOverride& importOverride )
                { return string_view{ importOverride._key } == TextureImportConfig::kTypeKey; } );
                if ( pDeclared != nullptr && pDeclared->_value == typeOverride._value )
                    return ImageWrite::Written;
                if ( bExists )
                    return ImageWrite::TypeDiffers;
                if ( pDeclared != nullptr )
                    pDeclared->_value = typeOverride._value;
                else
                    meta._listImportOverride.push_back( std::move( typeOverride ) );
                return FileUtil::writeFile( metaPath, meta.toXML() ).has_value() ? ImageWrite::Written : ImageWrite::Failed;
            }

            /**
             * @brief 툰 머티리얼 하나가 읽는 텍스처 원본을 모두 꺼내고 칸마다의 에셋 경로를 @p outArrPath 에 담습니다. 마스크 칸 셋은 한 장으로 묶어 같은 경로를 받습니다.
             * @details 쓰임(색 공간)은 칸이 정한다.
             */
            [[nodiscard]] static bool writeToonTextures( const ToonMaterialDef& toon, const vector<ModelImportTexture>& listTexture, const AbsolutePath& sourcePath,
                                                         EnumArray<ToonTextureSlot, string>& outArrPath )
            {
                const AbsolutePath rawTextureFolder = ModelImportMaterial::makeRawTextureFolder( sourcePath );
                ChannelSource      arrMask[kPackedChannelCount]{};
                TextureType        maskType{ TextureType::Data };
                for ( const ToonTextureSlot slot : EnumRange<ToonTextureSlot>{} )
                {
                    const optional<uint32>&         textureIndex = toon._arrTexture[slot];
                    const ModelImportTexture* const pTexture     = textureIndex.has_value() && *textureIndex < listTexture.size() ? &listTexture[*textureIndex] : nullptr;
                    if ( pTexture == nullptr || pTexture->_bytes.empty() )
                        continue; // 읽지 못한 이미지는 모을 때 알렸다(`collectSectionTextures`)
                    const ToonTextureSlotInfo& info = ToonTextureSlotInfo::get( slot );
                    if ( info.isMask() )
                    {
                        arrMask[info._maskChannel] = ChannelSource{ pTexture, toon._bMaskInRed == SW_TRUE ? 0u : info._maskChannel };
                        maskType                   = info._type;
                        continue;
                    }
                    if ( ModelImportMaterial::writeEmbeddedImage( *pTexture, info._type, rawTextureFolder, outArrPath[slot] ) == false )
                        return false;
                }

                ModelImportTexture mask;
                mask._fileStem = ModelImportUtil::makeFileStem( toon._name );
                mask._fileStem.append( "_mask" );
                if ( packChannels( arrMask, nullopt, sourcePath.str(), mask ) == false )
                    return false;
                if ( mask._bytes.empty() )
                    return true;
                string maskPath;
                if ( ModelImportMaterial::writeEmbeddedImage( mask, maskType, rawTextureFolder, maskPath ) == false )
                    return false;
                for ( const ToonTextureSlot slot : EnumRange<ToonTextureSlot>{} )
                {
                    const ToonTextureSlotInfo& info = ToonTextureSlotInfo::get( slot );
                    if ( info.isMask() && arrMask[info._maskChannel]._pTexture != nullptr )
                        outArrPath[slot] = maskPath;
                }
                return true;
            }

            /** @brief glTF 메시의 VRM 1인칭 가시성을 찾습니다. 적지 않은 메시(와 nullptr)는 비어 있습니다. 이름은 `ModelImportUtil::makeMeshName` 입니다. */
            static optional<MeshViewVisibility> findFirstPersonMode( const cgltf_data& data, const VrmAvatarDef& avatar, const cgltf_mesh* pMesh )
            {
                if ( pMesh == nullptr )
                    return nullopt;
                const string name = ModelImportUtil::makeMeshName( data, *pMesh );
                for ( const VrmFirstPersonMesh& annotated : avatar._listFirstPersonMesh )
                {
                    if ( string_view( annotated._mesh ) == name )
                        return annotated._mode;
                }
                return nullopt;
            }

            /** @brief 삼각형의 꼭짓점 중 머리 아래 본(`listHeadBone[본] == SW_TRUE`)에 가중치가 있는 것이 하나라도 있는지 알려 줍니다. */
            static bool triangleTouchesHead( const ModelImportUtil::ImportMesh& body, const vector<uint8>& listHeadBone, size_t triangle )
            {
                for ( uint32 corner = 0; corner < 3; ++corner )
                {
                    const ModelImportUtil::ImportVertex& vertex = body._listVertex[body._listIndex[triangle * 3 + corner]];
                    for ( uint32 influence = 0; influence < ModelImportUtil::kInfluenceCount; ++influence )
                    {
                        const uint32 joint          = vertex._arrJoint[influence];
                        const bool   bHeadInfluence = vertex._arrWeight[influence] > 0.0f && joint < listHeadBone.size() && listHeadBone[joint] == SW_TRUE;
                        if ( bHeadInfluence )
                            return true;
                    }
                }
                return false;
            }

            /** @brief glTF 머티리얼 하나를 PBR 머티리얼 값으로 읽습니다(@p rawName 이 머티리얼 파일 이름의 바탕이다. 텍스처는 glTF 이미지 이름이고, 이름이 없으면 머티리얼 이름에 칸 이름을 붙인다). 바깥 이미지 파일을 못 읽으면 false 입니다. */
            static bool readPBRMaterialValues( const cgltf_material& material, const string& rawName, const AbsolutePath& sourcePath, ModelImportPBRMaterial& outPBR )
            {
                using Internal                          = ModelImportMaterialInternal;
                const cgltf_pbr_metallic_roughness& pbr = material.pbr_metallic_roughness;
                outPBR._name                            = ModelImportUtil::makeFileStem( rawName.c_str() );
                outPBR._baseColor                       = float4{ pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2], pbr.base_color_factor[3] };
                outPBR._metallic                        = pbr.metallic_factor;
                outPBR._roughness                       = pbr.roughness_factor;
                const auto readTexture                  = [&]( const cgltf_texture* pTexture, string_view suffix, ModelImportTexture& outTexture )
                {
                    if ( pTexture == nullptr )
                        return true;
                    // 이미지 이름이 있으면 그 이름이다 — 머티리얼 여럿이 나눠 쓰는 아틀라스를 한 번만 꺼낸다.
                    const bool bNamed    = pTexture->image != nullptr && pTexture->image->name != nullptr && pTexture->image->name[0] != '\0';
                    outTexture._fileStem = bNamed ? ModelImportUtil::makeFileStem( pTexture->image->name ) : outPBR._name;
                    if ( bNamed == false )
                        outTexture._fileStem.append( suffix );
                    if ( pTexture->image != nullptr && readImageBytes( *pTexture->image, sourcePath, outTexture ) == false )
                        return false;
                    if ( outTexture._bytes.empty() )
                        SW_LOG_WARNING_ID( "ModelImporter.GlTFPBRTextureNoReadable", "glTF '%#': texture '%#' has no readable image bytes - the material samples white", sourcePath.str(), outTexture._fileStem );
                    return true;
                };
                for ( const PBRTextureSlot slot : EnumRange<PBRTextureSlot>{} )
                {
                    if ( readTexture( Internal::findTexture( material, slot ), Internal::getSlotInfo( slot )._suffix, outPBR._arrTexture[slot] ) == false )
                        return false;
                }
                Internal::warnUnreadTextures( material, sourcePath, outPBR._name );
                outPBR._emissiveColor     = float3{ material.emissive_factor[0], material.emissive_factor[1], material.emissive_factor[2] };
                outPBR._emissiveStrength  = material.has_emissive_strength != 0 ? material.emissive_strength.emissive_strength : 1.0f;
                outPBR._normalScale       = material.normal_texture.texture != nullptr ? material.normal_texture.scale : 1.0f;
                outPBR._occlusionStrength = material.occlusion_texture.texture != nullptr ? material.occlusion_texture.scale : 0.0f;
                if ( Internal::needsORMPacking( material ) )
                {
                    ModelImportTexture  occlusion;
                    ModelImportTexture& orm = outPBR._arrTexture[PBRTextureSlot::Orm];
                    if ( readTexture( material.occlusion_texture.texture, "_occlusion", occlusion ) == false )
                        return false;
                    const ModelImportTexture* const pMetallicRoughness = orm._bytes.empty() ? nullptr : &orm;
                    const ModelImportTexture* const pOcclusion         = occlusion._bytes.empty() ? nullptr : &occlusion;
                    const Internal::ChannelSource   arrSource[]        = {
                        {        pOcclusion, 0},
                        {pMetallicRoughness, 1},
                        {pMetallicRoughness, 2}
                    };
                    ModelImportTexture packed;
                    packed._fileStem = outPBR._name;
                    packed._fileStem.append( Internal::getSlotInfo( PBRTextureSlot::Orm )._suffix );
                    // 거칠기 · 금속도 텍스처가 없으면 값에 곱해도 그대로인 1 로 채운다.
                    if ( Internal::packChannels( arrSource, pMetallicRoughness == nullptr ? optional<uint8>{ Internal::kFullChannel } : nullopt, sourcePath.str(), packed ) == false )
                        return false;
                    orm = std::move( packed );
                }
                outPBR._bAlphaCutoff = material.alpha_mode == cgltf_alpha_mode_mask ? SW_TRUE : SW_FALSE;
                outPBR._alphaCutoff  = material.alpha_cutoff;
                outPBR._bTwoSided    = material.double_sided != 0 ? SW_TRUE : SW_FALSE;
                if ( material.alpha_mode == cgltf_alpha_mode_blend )
                    SW_LOG_WARNING_ID( "ModelImporter.GlTFBlendAlphaOpaque", "glTF '%#': material '%#' is alphaMode BLEND - the PBR material is opaque (no translucent PBR permutation)", sourcePath.str(), outPBR._name.c_str() );
                outPBR._bPresent = SW_TRUE;
                return true;
            }

            /**
             * @brief PBR 머티리얼 견본(`EngineDefaultAssets::_pbrMaterialTemplate`)의 글과 경로를 읽습니다. 모델마다 한 번 읽어 머티리얼마다 넘긴다(머티리얼마다 기본 에셋 표 · 견본을 다시 읽지 않는다).
             * @return 읽지 못하면 오류를 남기고 false 입니다.
             */
            static bool readPBRTemplate( const AbsolutePath& sourcePath, string& outTemplateText, string& outTemplatePath )
            {
                const unique_ptr<EngineDefaultAssets> pDefaultAssets = EngineDefaultAssets::load();
                if ( pDefaultAssets == nullptr || AssetIO::readTextAsset( AssetID{ pDefaultAssets->_pbrMaterialTemplate.get() }, outTemplateText ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFPBRMaterialTemplate", "glTF '%#': the PBR material template could not be read", sourcePath.str() );
                    return false;
                }
                outTemplatePath = string( pDefaultAssets->_pbrMaterialTemplate.get() );
                return true;
            }

            /** @brief PBR 머티리얼 하나의 텍스처 원본과 머티리얼(`writeSlotMaterial`)을 씁니다(`writePBRMaterial` 의 몸). 견본은 `readPBRTemplate`, 원본 서술은 `AssetImportPathFilter::readSourceMeta` 가 읽은 것이다. */
            static bool writePBRMaterialFile( const ModelImportPBRMaterial& pbr, string_view fileStem, string_view templateText, string_view templatePath, const AssetMeta& sourceMeta, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder )
            {
                const AbsolutePath rawTextureFolder = ModelImportMaterial::makeRawTextureFolder( sourcePath );
                if ( rawTextureFolder.empty() )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFNotUnderNo", "glTF '%#' is not under %#/ - there is no texture source folder for its material", sourcePath.str(), ModelImporter::kImportFolder.data() );
                    return false;
                }
                const AbsolutePath contentRoot = AssetPaths::findContentRootOf( sourcePath ).value_or( AbsolutePath{} ); // 위 원본 폴더를 찾았으면 뿌리도 있다
                // 텍스처 원본을 꺼내 두고(바이트가 같으면 건드리지 않는다) 텍스처 임포트가 만들 DDS 경로를 머티리얼에 적는다.
                auto writeSource = [&]( const ModelImportTexture& texture, TextureType type, string& outAssetPath )
                {
                    if ( texture._bytes.empty() )
                        return true;
                    // 원본이 이미 텍스처 원본 폴더의 파일이면 그대로 가리킨다. 내려받은 에셋은 이미지를 `Content/<x>/raw/textures/` 에 두므로 같은 이미지를 두 벌 두지 않는다.
                    const string importedID = texture._sourcePath.empty() ? string{} : TextureImporter::makeImportedTexturePath( AssetPaths::toContentAssetID( contentRoot, texture._sourcePath ) );
                    if ( importedID.empty() == false )
                    {
                        outAssetPath = importedID;
                        return true;
                    }
                    return ModelImportMaterial::writeEmbeddedImage( texture, type, rawTextureFolder, outAssetPath );
                };
                EnumArray<PBRTextureSlot, string> arrTexturePath;
                for ( const PBRTextureSlot slot : EnumRange<PBRTextureSlot>{} )
                {
                    if ( writeSource( pbr._arrTexture[slot], ModelImportMaterialInternal::getSlotInfo( slot )._type, arrTexturePath[slot] ) == false )
                        return false;
                }

                XMLDocument            document;
                MaterialTemplateWriter editor;
                if ( editor.parse( document, templateText ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFPBRMaterialTemplate2", "glTF '%#': the PBR material template is not a material", sourcePath.str() );
                    return false;
                }
                MaterialXML::writeName( editor._root, fileStem );
                auto setValue = [&]( MaterialStandardProperty property, const string& value )
                { editor.setDefaultValue( property._name, value ); };
                auto setTexture = [&]( MaterialStandardProperty property, const string& path )
                { editor.setAssetPath( property._name, path ); };
                setValue( kMaterialStandardProperties._color, ModelImportUtil::formatMaterialColor( pbr._baseColor ) );
                setValue( kMaterialStandardProperties._roughness, ModelImportUtil::formatMaterialNumber( pbr._roughness ) );
                setValue( kMaterialStandardProperties._metallic, ModelImportUtil::formatMaterialNumber( pbr._metallic ) );
                setValue( kMaterialStandardProperties._normalScale, ModelImportUtil::formatMaterialNumber( pbr._normalScale ) );
                setValue( kMaterialStandardProperties._occlusionStrength, ModelImportUtil::formatMaterialNumber( pbr._occlusionStrength ) );
                setValue( kMaterialStandardProperties._alphaCutoff, ModelImportUtil::formatMaterialNumber( pbr._alphaCutoff ) );
                // glTF alphaMode · doubleSided 는 머티리얼의 칸이다(MASK 는 `Mask`, 양면은 컬 없음 + 양면 조명).
                editor.setRenderState( pbr._bAlphaCutoff == SW_TRUE ? MaterialAlphaMode::Mask : MaterialAlphaMode::Opaque, pbr._bTwoSided == SW_TRUE );
                if ( pbr.isEmissive() )
                {
                    const MaterialRootParams rootShape{};
                    XMLFields::writeFieldText( editor._root, rootShape, rootShape._surfaceModel, EnumNameCache::getEnumName( MaterialSurfaceModel::Emissive ) ); // 이 모델의 변형만 발광 칸을 읽는다(pbr_lit.hlsl)
                    setValue( kMaterialStandardProperties._emissiveColor, ModelImportUtil::formatMaterialColor( float4{ pbr._emissiveColor, 1.0f } ) );
                    setValue( kMaterialStandardProperties._emissiveStrength, ModelImportUtil::formatMaterialNumber( pbr._emissiveStrength ) );
                }
                string writtenSlots;
                for ( const PBRTextureSlot slot : EnumRange<PBRTextureSlot>{} )
                {
                    const ModelImportMaterialInternal::PBRTextureSlotInfo& info = ModelImportMaterialInternal::getSlotInfo( slot );
                    setTexture( info._property, arrTexturePath[slot] );
                    if ( arrTexturePath[slot].empty() == false )
                        writtenSlots.append( " " ).append( info._suffix );
                }
                if ( editor._bMissingProperty )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFPBRMaterialTemplate3", "glTF '%#': the PBR material template lacks a property the importer fills", sourcePath.str() );
                    return false;
                }
                const AbsolutePath materialPath = ModelImportMaterial::makeSlotPath( sideFolder, fileStem );
                if ( ModelImportMaterial::writeSlotMaterial( document.saveToString(), templateText, templatePath, fileStem, sourceMeta, sideFolder ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedWritePBRMaterial", "Failed to write PBR material %#", materialPath.c_str() );
                    return false;
                }
                SW_LOG_INFO_ID( "ModelImporter.GlTFPBRMaterialAlbedo", "glTF '%#': PBR material %# (textures:%#)", sourcePath.str(), materialPath.c_str(), writtenSlots );
                return true;
            }

            /** @brief glTF 이미지 하나의 원본 바이트를 읽습니다(내장은 그대로, 바깥 파일은 원본 옆에서). 바깥 파일을 못 읽으면 오류를 남기고 false 입니다. */
            static bool readImageBytes( const cgltf_image& image, const AbsolutePath& sourcePath, ModelImportTexture& outTexture )
            {
                const string mimeType = image.mime_type != nullptr ? string( image.mime_type ) : string();
                outTexture._extension = ( mimeType == "image/jpeg" ) ? ".jpg" : ".png";
                if ( image.buffer_view != nullptr )
                {
                    const uint8* pBytes = cgltf_buffer_view_data( image.buffer_view );
                    if ( pBytes != nullptr )
                        outTexture._bytes.assign( pBytes, pBytes + image.buffer_view->size );
                    return true;
                }
                if ( image.uri == nullptr )
                    return true;
                if ( ModelImportUtil::isExternalURI( image.uri ) == false )
                {
                    // 본문에 든 이미지(`data:image/png;base64,…` — glTF Embedded 내보내기). 풀지 못하면 흰 텍스처로 임포트하지 않고 실패한다.
                    const string_view uri{ image.uri };
                    const size_t      comma = uri.find( ',' );
                    const string_view head  = uri.substr( 0, comma == string_view::npos ? 0 : comma );
                    const bool        bRead = StringUtil::endsWith( head, ";base64" ) && Base64Util::decode( uri.substr( comma + 1 ), outTexture._bytes );
                    if ( bRead == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImport.ImageDataUnreadable", "glTF '%#': an embedded image is not base64 data", sourcePath.str() );
                        return false;
                    }
                    if ( StringUtil::contains( head, "image/jpeg" ) )
                        outTexture._extension = ".jpg";
                    return true;
                }
                // 원본이 가리키는 바깥 파일을 못 읽으면 흰 텍스처로 임포트하지 않고 실패한다(빠진 파일이 결과에 말없이 묻힌다).
                const AbsolutePath imagePath = ModelImportUtil::resolveURI( sourcePath, image.uri );
                if ( imagePath.empty() )
                    return false; // 원본 뿌리 밖이거나 풀지 못했다 — resolveURI 가 까닭을 남겼다
                outTexture._extension  = PathUtil::getExtension( imagePath.str() );
                outTexture._sourcePath = imagePath.str();
                if ( AssetSourceLocator::readBytes( imagePath, outTexture._bytes ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImport.ImageFileMissing", "glTF '%#': cannot read its image file %#", sourcePath.str(), imagePath.c_str() );
                    return false;
                }
                return true;
            }
        };

        constexpr EnumArray<PBRTextureSlot, ModelImportMaterialInternal::PBRTextureSlotInfo> kArrPBRTextureSlot = EnumArray<PBRTextureSlot, ModelImportMaterialInternal::PBRTextureSlotInfo>::makeKeyed( {
            {  PBRTextureSlot::Albedo,       { &ModelImportMaterialInternal::findAlbedoView, kMaterialStandardProperties._albedoMap, TextureType::Color, "_albedo" }},
            {  PBRTextureSlot::Normal,      { &ModelImportMaterialInternal::findNormalView, kMaterialStandardProperties._normalMap, TextureType::Normal, "_normal" }},
            {     PBRTextureSlot::Orm,                  { &ModelImportMaterialInternal::findORMView, kMaterialStandardProperties._ormMap, TextureType::ORM, "_orm" }},
            {PBRTextureSlot::Emissive, { &ModelImportMaterialInternal::findEmissiveView, kMaterialStandardProperties._emissiveMap, TextureType::Color, "_emissive" }},
        } );

        const ModelImportMaterialInternal::PBRTextureSlotInfo& ModelImportMaterialInternal::getSlotInfo( PBRTextureSlot slot )
        {
            return kArrPBRTextureSlot[slot];
        }
    } // namespace

    bool ModelImportMaterial::readToonMaterials( const cgltf_data& data, string_view sourcePath, vector<ToonMaterialDef>& outListToon,
                                                 vector<string>& outListIgnored )
    {
        outListToon.clear();
        if ( data.json == nullptr || data.json_size == 0 )
            return true;
        JSONDocument document{ TextCase::Exact }; // glTF 키는 명세대로 철자 그대로다
        if ( document.parse( string_view( data.json, data.json_size ) ) == false )
            return true; // cgltf 가 이미 읽은 JSON 이다 — 여기서 못 읽을 일은 없지만, 못 읽으면 VRM 이 아닌 것으로 본다
        const JSONValue root       = document.getRoot();
        const JSONValue extensions = root.get( "extensions" );
        const JSONValue vrm0       = extensions.isObject() ? extensions.get( "VRM" ) : JSONValue{};
        const JSONValue materials  = root.get( "materials" );
        const size_t    count      = materials.isArray() ? materials.size() : 0;

        bool bVrm1 = extensions.isObject() && extensions.has( "VRMC_vrm" );
        for ( size_t index = 0; index < count && bVrm1 == false; ++index )
        {
            const JSONValue materialExtensions = materials.at( index ).get( "extensions" );
            bVrm1                              = materialExtensions.isObject() && materialExtensions.has( "VRMC_materials_mtoon" );
        }
        if ( vrm0.isObject() == false && bVrm1 == false )
            return true;

        outListToon.resize( count );
        const JSONValue materialProperties = vrm0.isObject() ? vrm0.get( "materialProperties" ) : JSONValue{};
        for ( size_t index = 0; index < count; ++index )
        {
            expected<ToonMaterialDef> read = unexpected( Error{ ErrorType::NotFound, "no material read" } );
            if ( bVrm1 )
            {
                read = ToonMaterialDef::readMtoon1Material( materials.at( index ), &outListIgnored );
            }
            else
            {
                // 0.x 는 materialProperties[i] 가 materials[i] 의 것이다(UniVRM 이 같은 순서로 쓴다).
                if ( materialProperties.isArray() == false || index >= materialProperties.size() )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.VRMMaterialNoMaterialProperties", "VRM '%#': material %# has no materialProperties entry", sourcePath, index );
                    return false;
                }
                read = ToonMaterialDef::readVrm0Material( materialProperties.at( index ), materials.at( index ), &outListIgnored );
            }
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.VRM", "VRM '%#': %#", sourcePath, read.error() );
                return false;
            }
            outListToon[index]       = std::move( *read );
            outListToon[index]._name = ModelImportUtil::makeNameOrNumbered( outListToon[index]._name.c_str(), "material", static_cast<uint64>( index ) );
        }
        return true;
    }

    bool ModelImportMaterial::readSectionPBRMaterials( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult )
    {
        inoutResult._listPBRMaterial.clear();
        if ( data.materials_count < 2 || findPBRMaterial( data ) == nullptr )
            return true;
        inoutResult._listPBRMaterial.resize( data.materials_count );
        for ( cgltf_size materialIndex = 0; materialIndex < data.materials_count; ++materialIndex )
        {
            const cgltf_material& material = data.materials[materialIndex];
            const string          rawName  = ModelImportUtil::makeNameOrNumbered( material.name, "material", static_cast<uint64>( materialIndex ) );
            if ( ModelImportMaterialInternal::readPBRMaterialValues( material, rawName, sourcePath, inoutResult._listPBRMaterial[materialIndex] ) == false )
                return false;
        }
        return true;
    }

    bool ModelImportMaterial::populateMaterialSections( ModelImportUtil::ImportMesh& inoutBody, const cgltf_data& data, const vector<string>& listMaterialName, string_view sourcePath, ModelImportResult& inoutResult )
    {
        // 1인칭 본(머리) 아래 본 — Auto 메시는 이 본에 가중치가 있는 꼭짓점을 가진 삼각형을 3인칭 전용으로 나눈다(UniVRM 과 같다).
        const Skeleton& skeleton = inoutResult._skeleton;
        vector<uint8>   listHeadBone( skeleton.getBoneCount(), SW_FALSE );
        // 1인칭 본이 없으면(비었거나 스켈레톤에 없음 — VRM 읽기가 없는 본을 알렸다) 3인칭 전용 삼각형이 없다.
        const optional<uint32> headBone = inoutResult._avatar._firstPersonBone.empty() ? optional<uint32>{} : skeleton.findBoneIndex( hashed_string( inoutResult._avatar._firstPersonBone ) );
        for ( uint32 bone = 0; headBone.has_value() && bone < skeleton.getBoneCount(); ++bone )
        {
            const int32 parent = skeleton.getBone( bone )._parentIndex;
            listHeadBone[bone] = ( bone == *headBone || ( parent >= 0 && listHeadBone[static_cast<uint32>( parent )] == SW_TRUE ) ) ? SW_TRUE : SW_FALSE;
        }

        // 삼각형마다 묶음 열쇠 — (머티리얼 번호, 가시성). 머티리얼이 없는 삼각형은 어느 구간에도 들지 않고 뒤에 남는다(그리는 컴포넌트가 없다).
        const size_t     triangleCount    = inoutBody._listTriangleMaterial.size();
        constexpr uint32 kNoSection       = 0xFFFFFFFFu;
        constexpr uint32 kVisibilityCount = static_cast<uint32>( MeshViewVisibility::Count );
        vector<uint32>   listKey( triangleCount, kNoSection );
        uint32           noMaterialCount{ 0 };
        // 1인칭 가시성은 glTF 메시마다 하나다 — 메시마다 한 번 찾아 둔다(삼각형마다 메시 이름을 짓고 표를 훑으면 삼각형 수 × 표 길이다).
        vector<optional<MeshViewVisibility>> listMeshMode( data.meshes_count );
        for ( cgltf_size meshIndex = 0; meshIndex < data.meshes_count; ++meshIndex )
        {
            listMeshMode[meshIndex] = ModelImportMaterialInternal::findFirstPersonMode( data, inoutResult._avatar, &data.meshes[meshIndex] );
        }
        for ( size_t triangle = 0; triangle < triangleCount; ++triangle )
        {
            const cgltf_material* pMaterial = inoutBody._listTriangleMaterial[triangle];
            if ( pMaterial == nullptr || static_cast<size_t>( pMaterial - data.materials ) >= listMaterialName.size() )
            {
                ++noMaterialCount;
                continue;
            }
            const cgltf_mesh* const            pSourceMesh = triangle < inoutBody._listTriangleSourceMesh.size() ? inoutBody._listTriangleSourceMesh[triangle] : nullptr;
            const optional<MeshViewVisibility> mode        = pSourceMesh != nullptr ? listMeshMode[static_cast<size_t>( pSourceMesh - data.meshes )] : nullopt;
            const bool                         bAutoHead   = mode == nullopt && ModelImportMaterialInternal::triangleTouchesHead( inoutBody, listHeadBone, triangle );
            const MeshViewVisibility           visibility  = bAutoHead ? MeshViewVisibility::ThirdPersonOnly : mode.value_or( MeshViewVisibility::Both );
            listKey[triangle]                              = static_cast<uint32>( pMaterial - data.materials ) * kVisibilityCount + static_cast<uint32>( visibility );
        }
        if ( noMaterialCount > 0 )
            SW_LOG_WARNING_ID( "ModelImporter.VRMModelTrianglesNo", "Model with material sections: %# triangles have no material - no mesh section draws them", noMaterialCount );

        // 열쇠 순서로 삼각형을 다시 놓고(안정 정렬 — 같은 묶음 안의 원본 순서를 지킨 뒤 묶음마다 최적화한다), 구간 표를 만든다.
        vector<uint32> listOrder( triangleCount );
        for ( uint32 triangle = 0; triangle < static_cast<uint32>( triangleCount ); ++triangle )
        {
            listOrder[triangle] = triangle;
        }
        VectorUtil::sort<SortStability::Stable>( listOrder, [&listKey]( uint32 lhs, uint32 rhs )
        { return listKey[lhs] < listKey[rhs]; } );
        vector<uint32>                listIndex;
        vector<const cgltf_material*> listMaterial;
        vector<const cgltf_mesh*>     listSourceMesh;
        listIndex.reserve( inoutBody._listIndex.size() );
        for ( const uint32 triangle : listOrder )
        {
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                listIndex.push_back( inoutBody._listIndex[triangle * 3 + corner] );
            }
            listMaterial.push_back( inoutBody._listTriangleMaterial[triangle] );
            listSourceMesh.push_back( triangle < inoutBody._listTriangleSourceMesh.size() ? inoutBody._listTriangleSourceMesh[triangle] : nullptr );
        }
        inoutBody._listIndex              = std::move( listIndex );
        inoutBody._listTriangleMaterial   = std::move( listMaterial );
        inoutBody._listTriangleSourceMesh = std::move( listSourceMesh );

        unordered_set<string>         uniqueUsedStem;
        unordered_map<uint32, string> mapMaterialStem;
        size_t                        begin = 0;
        while ( begin < triangleCount && listKey[listOrder[begin]] != kNoSection )
        {
            const uint32 key = listKey[listOrder[begin]];
            size_t       end = begin;
            while ( end < triangleCount && listKey[listOrder[end]] == key )
            {
                ++end;
            }
            ModelImportGeometry::optimizeTriangleRange( inoutBody, begin, end );
            const uint32             materialIndex = key / kVisibilityCount;
            const MeshViewVisibility visibility    = static_cast<MeshViewVisibility>( key % kVisibilityCount );
            ModelImportSection       section{};
            section._materialIndex = materialIndex;
            auto stemIt            = mapMaterialStem.find( materialIndex );
            if ( stemIt == mapMaterialStem.end() )
            {
                stemIt = mapMaterialStem.emplace( materialIndex, ModelImportUtil::makeFileStem( listMaterialName[materialIndex] ) ).first;
                if ( uniqueUsedStem.insert( stemIt->second ).second == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.MaterialNameTaken", "glTF '%#': two materials write the same file name '%#' (material '%#') - rename one of them in the source", sourcePath, stemIt->second.c_str(),
                                     listMaterialName[materialIndex].c_str() );
                    return false;
                }
            }
            section._fileStem    = stemIt->second;
            section._sectionName = section._fileStem;
            section._sectionName.append( visibility == MeshViewVisibility::ThirdPersonOnly ? "_tp" : ( visibility == MeshViewVisibility::FirstPersonOnly ? "_fp" : "" ) );
            section._firstIndex                  = static_cast<uint32>( begin * 3 );
            section._indexCount                  = static_cast<uint32>( ( end - begin ) * 3 );
            section._personVisibility            = visibility;
            const cgltf_material& sourceMaterial = data.materials[materialIndex]; // 날 이름(파일 이름 꼴로 바꾸기 전) — 대소문자만 다른 두 머티리얼도 가른다
            section._sourceMaterial              = sourceMaterial.name != nullptr ? string( sourceMaterial.name ) : listMaterialName[materialIndex];
            const cgltf_mesh* pSource            = inoutBody._listTriangleSourceMesh[begin];
            section._sourceNode                  = pSource != nullptr && pSource->name != nullptr ? string( pSource->name ) : string{};
            inoutResult._listSection.push_back( std::move( section ) );
            begin = end;
        }
        // 구간 없는 꼬리(머티리얼 없는 삼각형)도 순서만 최적화한다.
        if ( begin < triangleCount )
            ModelImportGeometry::optimizeTriangleRange( inoutBody, begin, triangleCount );
        return true;
    }

    bool ModelImportMaterial::collectSectionTextures( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult )
    {
        vector<uint8> listUsed( data.textures_count, SW_FALSE );
        for ( const ModelImportSection& section : inoutResult._listSection )
        {
            const ToonMaterialDef& toon = inoutResult._listToonMaterial[section._materialIndex];
            for ( const optional<uint32>& textureIndex : toon._arrTexture )
            {
                if ( textureIndex.has_value() == false )
                    continue;
                if ( *textureIndex >= data.textures_count )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ToonTextureOutOfRange", "glTF '%#': material '%#' uses texture %#, but the file has %# textures", sourcePath.str(), toon._name, *textureIndex, data.textures_count );
                    return false;
                }
                listUsed[*textureIndex] = SW_TRUE;
            }
        }

        inoutResult._listTexture.assign( data.textures_count, ModelImportTexture{} );
        for ( cgltf_size textureIndex = 0; textureIndex < data.textures_count; ++textureIndex )
        {
            const cgltf_image* pImage = data.textures[textureIndex].image;
            if ( listUsed[textureIndex] == SW_FALSE )
                continue;
            ModelImportTexture& texture = inoutResult._listTexture[textureIndex];
            if ( pImage != nullptr )
            {
                texture._fileStem = ModelImportUtil::makeFileStem( ModelImportUtil::makeNameOrNumbered( pImage->name, "image", static_cast<uint64>( pImage - data.images ) ) );
                if ( ModelImportMaterialInternal::readImageBytes( *pImage, sourcePath, texture ) == false )
                    return false;
            }
            if ( texture._bytes.empty() )
                SW_LOG_WARNING_ID( "ModelImporter.GlTFTextureNoReadable", "glTF '%#': texture %# has no readable image bytes - the material samples white", sourcePath.str(), textureIndex );
        }
        return true;
    }

    bool ModelImportMaterial::writeMaterialSections( const ModelImportResult& result, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder )
    {
        if ( result._listSection.empty() )
            return true;
        AssetMeta sourceMeta; // 머티리얼 리맵을 슬롯마다 다시 읽지 않는다
        if ( AssetImportPathFilter::readSourceMeta( sourcePath, sourceMeta ) == false )
            return false; // 읽기가 이유를 남겼다 — 리맵을 버리고 만든 머티리얼로 대신하지 않는다
        if ( result._listPBRMaterial.empty() == false )
        {
            string templateText;
            string templatePath;
            if ( ModelImportMaterialInternal::readPBRTemplate( sourcePath, templateText, templatePath ) == false )
                return false;
            unordered_set<string> uniqueWrittenStem; // 구간마다 쓴 목록을 훑지 않는다
            for ( const ModelImportSection& section : result._listSection )
            {
                if ( uniqueWrittenStem.insert( section._fileStem ).second == false )
                    continue;
                if ( ModelImportMaterialInternal::writePBRMaterialFile( result._listPBRMaterial[section._materialIndex], section._fileStem, templateText, templatePath, sourceMeta, sourcePath, sideFolder ) == false )
                    return false;
            }
            SW_LOG_INFO_ID( "ModelImporter.GlTFPbrMaterialSections", "glTF '%#': %# material sections, %# PBR materials", sourcePath.str(), result._listSection.size(), uniqueWrittenStem.size() );
            return true;
        }
        // 툰 머티리얼 견본의 경로는 엔진 기본 에셋 표에 있다. 이 함수는 워커에서도 도므로 서비스를 찾지 않고 데이터에서 표를 읽는다.
        const unique_ptr<EngineDefaultAssets> pDefaultAssets = EngineDefaultAssets::load();
        if ( pDefaultAssets == nullptr )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFEngineDefaultAssets", "glTF '%#': the engine default assets could not be read - no toon material template for the sections", sourcePath.str() );
            return false;
        }
        string toonTemplateText;
        if ( AssetIO::readTextAsset( AssetID{ pDefaultAssets->_toonMaterialTemplate.get() }, toonTemplateText ) == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.ToonTemplateUnreadable", "glTF '%#': the toon material template could not be read", sourcePath.str() );
            return false;
        }

        unordered_set<string> uniqueWrittenStem;
        for ( const ModelImportSection& section : result._listSection )
        {
            // 같은 머티리얼의 구간(1인칭 가시성이 다른)은 머티리얼 파일 하나를 쓴다.
            if ( uniqueWrittenStem.insert( section._fileStem ).second == false )
                continue;
            const ToonMaterialDef&             toon = result._listToonMaterial[section._materialIndex];
            EnumArray<ToonTextureSlot, string> arrTexturePath;
            if ( ModelImportMaterialInternal::writeToonTextures( toon, result._listTexture, sourcePath, arrTexturePath ) == false )
                return false;
            const string materialText = ToonMaterialDef::makeMaterialXML( toon, arrTexturePath, toonTemplateText );
            if ( materialText.empty() || writeSlotMaterial( materialText, toonTemplateText, pDefaultAssets->_toonMaterialTemplate.get(), section._fileStem, sourceMeta, sideFolder ) == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.FailedWriteToonMaterial", "Failed to write toon material '%#' of %#", section._fileStem.c_str(), sourcePath.str() );
                return false;
            }
        }
        if ( result._listIgnoredMaterialKey.empty() == false )
        {
            SW_LOG_WARNING_ID( "ModelImporter.VRMMaterialKeysToon", "VRM '%#': material keys the toon material does not support (ignored): %#", sourcePath.str(),
                               StringUtil::join( result._listIgnoredMaterialKey, ", " ) );
        }
        SW_LOG_INFO_ID( "ModelImporter.VRMMaterialSectionsTexture", "VRM '%#': %# material sections, %# texture sources", sourcePath.str(), result._listSection.size(), result._listTexture.size() );
        return true;
    }

    const cgltf_material* ModelImportMaterial::findPBRMaterial( const cgltf_data& data )
    {
        using Internal = ModelImportMaterialInternal;
        for ( cgltf_size materialIndex = 0; materialIndex < data.materials_count; ++materialIndex )
        {
            const cgltf_material& material       = data.materials[materialIndex];
            bool                  bNeedsMaterial = Internal::hasEmissiveFactor( material ) || material.occlusion_texture.texture != nullptr;
            for ( const PBRTextureSlot slot : EnumRange<PBRTextureSlot>{} )
            {
                bNeedsMaterial = bNeedsMaterial || Internal::findTexture( material, slot ) != nullptr;
            }
            if ( bNeedsMaterial )
                return &material;
        }
        return nullptr;
    }

    bool ModelImportMaterial::isPackedImage( const cgltf_data& data, const cgltf_image& image )
    {
        using Internal = ModelImportMaterialInternal;
        for ( cgltf_size materialIndex = 0; materialIndex < data.materials_count; ++materialIndex )
        {
            const cgltf_material& material = data.materials[materialIndex];
            const bool            bUsed    = Internal::getImage( material.occlusion_texture.texture ) == &image || Internal::getImage( material.pbr_metallic_roughness.metallic_roughness_texture.texture ) == &image;
            if ( bUsed && Internal::needsORMPacking( material ) )
                return true;
        }
        return false;
    }

    bool ModelImportMaterial::readPBRMaterial( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult )
    {
        const cgltf_material* pMaterial = findPBRMaterial( data );
        if ( pMaterial == nullptr )
            return true;
        const string rawName = pMaterial->name != nullptr && pMaterial->name[0] != '\0' ? string( pMaterial->name ) : string( "material" );
        return ModelImportMaterialInternal::readPBRMaterialValues( *pMaterial, rawName, sourcePath, inoutResult._pbrMaterial );
    }

    bool ModelImportMaterial::writePBRMaterial( const ModelImportResult& result, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder )
    {
        const ModelImportPBRMaterial& pbr = result._pbrMaterial;
        if ( pbr._bPresent == SW_FALSE )
            return true;
        string    templateText;
        string    templatePath;
        AssetMeta sourceMeta;
        return AssetImportPathFilter::readSourceMeta( sourcePath, sourceMeta ) && ModelImportMaterialInternal::readPBRTemplate( sourcePath, templateText, templatePath ) &&
               ModelImportMaterialInternal::writePBRMaterialFile( pbr, pbr._name, templateText, templatePath, sourceMeta, sourcePath, sideFolder );
    }

    bool ModelImportMaterial::writeEmbeddedImage( const ModelImportTexture& texture, TextureType type, const AbsolutePath& rawTextureFolder, string& outAssetPath )
    {
        using Internal                           = ModelImportMaterialInternal;
        const optional<AbsolutePath> contentRoot = rawTextureFolder.empty() ? nullopt : AssetPaths::findContentRootOf( rawTextureFolder );
        if ( contentRoot.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.EmbeddedImageNotUnderTextures", "The embedded image '%#' has no texture source folder - its model is not under %#/ of a content root", texture._fileStem.c_str(), ModelImporter::kImportFolder.data() );
            return false;
        }
        // 같은 이미지를 색과 노멀로 함께 쓰면 쓰임을 선언하는 원본이 둘이어야 한다 — 뒤의 쓰임이 이름에 쓰임을 붙인다.
        string typeStem = texture._fileStem;
        typeStem.append( "_" ).append( StringUtil::toLower( EnumNameCache::getEnumName( type ) ) );
        for ( const string_view stem : { string_view{ texture._fileStem }, string_view{ typeStem } } )
        {
            const AbsolutePath         rawPath = ModelImportUtil::makeSidePath( rawTextureFolder, stem, texture._extension );
            const Internal::ImageWrite result  = Internal::writeImageSource( *contentRoot, rawPath, texture._bytes, type );
            if ( result == Internal::ImageWrite::Failed )
                return false;
            if ( result == Internal::ImageWrite::TypeDiffers )
                continue;
            outAssetPath = TextureImporter::makeImportedTexturePath( AssetPaths::toContentAssetID( *contentRoot, rawPath.str() ) );
            return true;
        }
        SW_LOG_ERROR_ID( "ModelImporter.EmbeddedImageTypeTaken", "The embedded image '%#' has no free name for its type '%#' in %#", texture._fileStem.c_str(), EnumNameCache::getEnumName( type ), rawTextureFolder.c_str() );
        return false;
    }

    bool ModelImportMaterial::tryMakeMaterialDeltaText( string_view fullText, string_view templateText, string_view templatePath, string_view fileStem, string& outText )
    {
        string deltaText;
        if ( DataInheritance::tryMakeDelta( fullText, templateText, MaterialXML::makeInheritanceSchema(), templatePath, deltaText ) == false )
            return false;
        XMLDocument document;
        if ( document.parse( deltaText ) == false )
            return false;
        const XMLNode root = document.getRoot( "MaterialDef" );
        if ( root.isValid() == false )
            return false;
        MaterialXML::writeName( root, fileStem );
        outText = document.saveToString();
        return true;
    }

    string ModelImportMaterial::makeRemapMaterialText( string_view fileStem, string_view materialReference )
    {
        XMLDocument                  document;
        const XMLNode                root           = document.appendRoot( "MaterialDef" );
        constexpr AssetFormatVersion kFormatVersion = Material::kAssetType._formatVersion; // 상수로 읽는다 - 칸을 직접 쓰면 Engine 이 내보내지 않는 접미사 표까지 링크한다
        AssetXMLFormat::writeXMLVersion( root, kFormatVersion );
        MaterialXML::writeName( root, fileStem );
        root.setAttribute( DataInheritance::kBaseAttribute, materialReference );
        return document.saveToString();
    }

    bool ModelImportMaterial::writeSlotMaterial( string_view fullText, string_view templateText, string_view templatePath, string_view fileStem, const AssetMeta& sourceMeta, const AbsolutePath& sideFolder )
    {
        // 원본 `.meta` 가 이 슬롯을 손 머티리얼로 바꿨으면(`_listMaterialRemap`, 유니티 externalObjects) 슬롯이 그 머티리얼을 가리키고 만든 값은 쓰지 않는다.
        const AssetMaterialRemap* pRemap = VectorUtil::findIf( sourceMeta._listMaterialRemap, [fileStem]( const AssetMaterialRemap& remap )
        { return string_view{ remap._slot } == fileStem; } );
        string                    text;
        if ( pRemap != nullptr )
            text = makeRemapMaterialText( fileStem, pRemap->_material );
        else if ( tryMakeMaterialDeltaText( fullText, templateText, templatePath, fileStem, text ) == false )
            return false;
        return FileUtil::writeFile( makeSlotPath( sideFolder, fileStem ), text ).has_value();
    }

    AbsolutePath ModelImportMaterial::makeSlotPath( const AbsolutePath& sideFolder, string_view fileStem )
    {
        return ModelImportUtil::makeSidePath( ModelImporter::makeImportedFormatFolder( sideFolder, ".material" ), fileStem, ".material" );
    }

    AbsolutePath ModelImportMaterial::makeRawTextureFolder( const AbsolutePath& sourcePath )
    {
        // 모델 원본과 같은 도메인의 텍스처 원본 자리다(`Content/<x>/raw/models/<y>.glb` → `Content/<x>/raw/textures/<y>`).
        const optional<AbsolutePath>                         contentRoot = AssetPaths::findContentRootOf( sourcePath );
        const optional<AssetImportPipeline::AssetSourcePath> site        = contentRoot.has_value() ? AssetImportPipeline::findSourcePath( *contentRoot, sourcePath, ModelImporter::kImportFolder ) : nullopt;
        if ( site.has_value() == false )
            return {};
        return site->makeSourceDomainFolder().join( TextureImporter::kImportFolder ).join( PathUtil::removeExtension( site->_relativePath ) );
    }
} // namespace sw::editor

#include "ModelImportMaterial.cpp.gen.inl"
