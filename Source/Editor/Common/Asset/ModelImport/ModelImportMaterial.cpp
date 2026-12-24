/**
 * @file ModelImportMaterial.cpp
 * @brief 모델 임포트의 VRM 툰 머티리얼 읽기 · 머티리얼 구간 표 만들기 · 구간 텍스처 모으기 · 구간 머티리얼 쓰기입니다.
 */
#include "pch.h"

#include "Editor/Common/Asset/ModelImport/ModelImportMaterial.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Encoding/Base64Util.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/AssetImportDigestUtil.h"
#include "Editor/Common/Asset/AssetImportPathFilter.h"
#include "Editor/Common/Asset/AssetSourceLocator.h"
#include "Editor/Common/Asset/ImportedAssetStore.h"
#include "Editor/Common/Asset/ModelImport/ModelImportGeometry.h"
#include "Editor/Common/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/ModelImport/ToonMaterialDef.h"
#include "Editor/Common/Asset/Texture/RawImageData.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"

#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Material/MaterialXML.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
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
            expected<ToonMaterialDef> read = unexpected( Error{ ErrorKind::NotFound, "no material read" } );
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

    VrmFirstPersonMode ModelImportMaterial::findFirstPersonMode( const cgltf_data& data, const VrmAvatarDef& avatar, const cgltf_mesh* pMesh )
    {
        if ( pMesh == nullptr )
            return VrmFirstPersonMode::Auto;
        const string name = ModelImportUtil::makeMeshName( data, *pMesh );
        for ( const VrmFirstPersonMesh& annotated : avatar._listFirstPersonMesh )
        {
            if ( string_view( annotated._mesh ) == name )
                return annotated._mode;
        }
        return VrmFirstPersonMode::Auto;
    }

    bool ModelImportMaterial::triangleTouchesHead( const ModelImportUtil::ImportMesh& body, const vector<uint8>& listHeadBone, size_t triangle )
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

    bool ModelImportMaterial::readSectionPBRMaterials( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult )
    {
        inoutResult._listPBRMaterial.clear();
        bool bAnyTextured = false;
        for ( cgltf_size materialIndex = 0; materialIndex < data.materials_count; ++materialIndex )
        {
            const cgltf_material& material = data.materials[materialIndex];
            bAnyTextured                   = bAnyTextured || ( material.has_pbr_metallic_roughness != 0 && material.pbr_metallic_roughness.base_color_texture.texture != nullptr );
        }
        if ( data.materials_count < 2 || bAnyTextured == false )
            return true;
        inoutResult._listPBRMaterial.resize( data.materials_count );
        for ( cgltf_size materialIndex = 0; materialIndex < data.materials_count; ++materialIndex )
        {
            const cgltf_material& material = data.materials[materialIndex];
            const string          rawName  = ModelImportUtil::makeNameOrNumbered( material.name, "material", static_cast<uint64>( materialIndex ) );
            if ( readPBRMaterialValues( material, rawName, sourcePath, inoutResult._listPBRMaterial[materialIndex] ) == false )
                return false;
        }
        return true;
    }

    void ModelImportMaterial::populateMaterialSections( ModelImportUtil::ImportMesh& inoutBody, const cgltf_data& data, const vector<string>& listMaterialName, ModelImportResult& inoutResult )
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
        constexpr uint32 kVisibilityCount = static_cast<uint32>( MeshPersonVisibility::Count );
        vector<uint32>   listKey( triangleCount, kNoSection );
        uint32           noMaterialCount{ 0 };
        // 1인칭 가시성은 glTF 메시마다 하나다 — 메시마다 한 번 찾아 둔다(삼각형마다 메시 이름을 짓고 표를 훑으면 삼각형 수 × 표 길이다).
        vector<VrmFirstPersonMode> listMeshMode( data.meshes_count );
        for ( cgltf_size meshIndex = 0; meshIndex < data.meshes_count; ++meshIndex )
        {
            listMeshMode[meshIndex] = findFirstPersonMode( data, inoutResult._avatar, &data.meshes[meshIndex] );
        }
        for ( size_t triangle = 0; triangle < triangleCount; ++triangle )
        {
            const cgltf_material* pMaterial = inoutBody._listTriangleMaterial[triangle];
            if ( pMaterial == nullptr || static_cast<size_t>( pMaterial - data.materials ) >= listMaterialName.size() )
            {
                ++noMaterialCount;
                continue;
            }
            const cgltf_mesh* const  pSourceMesh = triangle < inoutBody._listTriangleSourceMesh.size() ? inoutBody._listTriangleSourceMesh[triangle] : nullptr;
            const VrmFirstPersonMode mode        = pSourceMesh != nullptr ? listMeshMode[static_cast<size_t>( pSourceMesh - data.meshes )] : VrmFirstPersonMode::Auto;
            MeshPersonVisibility     visibility  = MeshPersonVisibility::Both;
            if ( mode == VrmFirstPersonMode::ThirdPersonOnly )
                visibility = MeshPersonVisibility::ThirdPersonOnly;
            else if ( mode == VrmFirstPersonMode::FirstPersonOnly )
                visibility = MeshPersonVisibility::FirstPersonOnly;
            else if ( mode == VrmFirstPersonMode::Auto && triangleTouchesHead( inoutBody, listHeadBone, triangle ) )
                visibility = MeshPersonVisibility::ThirdPersonOnly;
            listKey[triangle] = static_cast<uint32>( pMaterial - data.materials ) * kVisibilityCount + static_cast<uint32>( visibility );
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
            const uint32               materialIndex = key / kVisibilityCount;
            const MeshPersonVisibility visibility    = static_cast<MeshPersonVisibility>( key % kVisibilityCount );
            ModelImportSection         section{};
            section._materialIndex = materialIndex;
            auto stemIt            = mapMaterialStem.find( materialIndex );
            if ( stemIt == mapMaterialStem.end() )
            {
                const string baseStem = ModelImportUtil::makeFileStem( listMaterialName[materialIndex] );
                stemIt                = mapMaterialStem.emplace( materialIndex, ModelImportUtil::makeUniqueStem( baseStem, uniqueUsedStem ) ).first;
            }
            section._fileStem    = stemIt->second;
            section._sectionName = section._fileStem;
            section._sectionName.append( visibility == MeshPersonVisibility::ThirdPersonOnly ? "_tp" : ( visibility == MeshPersonVisibility::FirstPersonOnly ? "_fp" : "" ) );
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
    }

    bool ModelImportMaterial::collectSectionTextures( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult )
    {
        vector<uint8> listUsed( data.textures_count, SW_FALSE );
        for ( const ModelImportSection& section : inoutResult._listSection )
        {
            const ToonMaterialDef& toon = inoutResult._listToonMaterial[section._materialIndex];
            for ( const optional<uint32>& textureIndex : { toon._baseColorTexture, toon._shadeTexture, toon._emissiveTexture, toon._matcapTexture, toon._normalTexture,
                                                           toon._rimMultiplyTexture, toon._shadingShiftTexture, toon._outlineWidthTexture, toon._uvAnimationMaskTexture } )
            {
                if ( textureIndex.has_value() && *textureIndex < data.textures_count )
                    listUsed[*textureIndex] = SW_TRUE;
            }
        }

        // 이미지 이름 → 파일 이름(이미지 순서로 번호를 매겨 결정적이다).
        vector<string>        listImageStem( data.images_count );
        unordered_set<string> uniqueUsedStem;
        for ( cgltf_size imageIndex = 0; imageIndex < data.images_count; ++imageIndex )
        {
            const string baseName     = ModelImportUtil::makeFileStem( ModelImportUtil::makeNameOrNumbered( data.images[imageIndex].name, "image", static_cast<uint64>( imageIndex ) ) );
            listImageStem[imageIndex] = ModelImportUtil::makeUniqueStem( baseName, uniqueUsedStem );
        }

        inoutResult._listTexture.assign( data.textures_count, ModelImportTexture{} );
        for ( cgltf_size textureIndex = 0; textureIndex < data.textures_count; ++textureIndex )
        {
            const cgltf_image* pImage = data.textures[textureIndex].image;
            if ( listUsed[textureIndex] == SW_FALSE || pImage == nullptr )
                continue;
            ModelImportTexture& texture = inoutResult._listTexture[textureIndex];
            texture._fileStem           = listImageStem[static_cast<size_t>( pImage - data.images )];
            if ( readImageBytes( *pImage, sourcePath, texture ) == false )
                return false;
            if ( texture._bytes.empty() )
                SW_LOG_WARNING_ID( "ModelImporter.GlTFTextureNoReadable", "glTF '%#': texture %# has no readable image bytes - the material samples white", sourcePath.str(), textureIndex );
        }
        return true;
    }

    bool ModelImportMaterial::writeMaterialSections( const AssetPaths& assetPaths, const ModelImportResult& result, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder )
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
            if ( readPBRTemplate( sourcePath, templateText, templatePath ) == false )
                return false;
            unordered_set<string> uniqueWrittenStem; // 구간마다 쓴 목록을 훑지 않는다
            for ( const ModelImportSection& section : result._listSection )
            {
                if ( uniqueWrittenStem.insert( section._fileStem ).second == false )
                    continue;
                if ( writePBRMaterialFile( assetPaths, result._listPBRMaterial[section._materialIndex], section._fileStem, templateText, templatePath, sourceMeta, sourcePath, sideFolder ) == false )
                    return false;
            }
            SW_LOG_INFO_ID( "ModelImporter.GlTFPbrMaterialSections", "glTF '%#': %# material sections, %# PBR materials", sourcePath.str(), result._listSection.size(), uniqueWrittenStem.size() );
            return true;
        }
        const AbsolutePath rawTextureFolder = makeRawTextureFolder( sourcePath );
        // 쓰임마다 따로 꺼낸다 — 색(sRGB) · 노멀(BC5) · 마스크(셋을 합친 선형 한 장, `writeToonMask`). 같은 glTF 텍스처가 두 쓰임이면 두 벌이다.
        const size_t   textureCount = result._listTexture.size();
        vector<string> listTexturePath( textureCount );
        vector<string> listNormalPath( textureCount );
        vector<uint8>  listColorUse( textureCount, SW_FALSE );
        vector<uint8>  listNormalUse( textureCount, SW_FALSE );
        auto           markUse = [textureCount]( vector<uint8>& listUse, optional<uint32> textureIndex )
        {
            if ( textureIndex.has_value() && *textureIndex < textureCount )
                listUse[*textureIndex] = SW_TRUE;
        };
        for ( const ModelImportSection& section : result._listSection )
        {
            const ToonMaterialDef& toon = result._listToonMaterial[section._materialIndex];
            for ( const optional<uint32>& textureIndex : { toon._baseColorTexture, toon._shadeTexture, toon._emissiveTexture, toon._matcapTexture, toon._rimMultiplyTexture } )
            {
                markUse( listColorUse, textureIndex );
            }
            markUse( listNormalUse, toon._normalTexture );
        }
        for ( size_t textureIndex = 0; textureIndex < textureCount; ++textureIndex )
        {
            const ModelImportTexture& texture = result._listTexture[textureIndex];
            if ( texture._bytes.empty() || rawTextureFolder.empty() )
                continue;
            if ( listColorUse[textureIndex] == SW_TRUE &&
                 writeEmbeddedImage( assetPaths, texture, TextureKind::Color, kToonImageGroup, rawTextureFolder, listTexturePath[textureIndex], {} ) == false )
                return false;
            if ( listNormalUse[textureIndex] == SW_TRUE &&
                 writeEmbeddedImage( assetPaths, texture, TextureKind::Normal, getEnumName( TextureKind::Normal ), rawTextureFolder, listNormalPath[textureIndex], {} ) == false )
                return false;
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
            const ToonMaterialDef& toon = result._listToonMaterial[section._materialIndex];
            string                 maskPath;
            if ( writeToonMask( assetPaths, result, toon, sourcePath, rawTextureFolder, maskPath ) == false )
                return false;
            const string materialText = ToonMaterialDef::makeMaterialXML( toon, listTexturePath, listNormalPath, maskPath, toonTemplateText );
            if ( materialText.empty() || writeSharedMaterial( assetPaths, materialText, toonTemplateText, pDefaultAssets->_toonMaterialTemplate.get(), section._fileStem, sourceMeta, sourcePath, sideFolder ) == false )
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

    bool ModelImportMaterial::writeToonMask( const AssetPaths& assetPaths, const ModelImportResult& result, const ToonMaterialDef& toon, const AbsolutePath& sourcePath,
                                             const AbsolutePath& rawTextureFolder, string& outMaskPath )
    {
        outMaskPath.clear();
        static constexpr size_t kMaskChannelCount = 3;
        const optional<uint32>  arrIndex[kMaskChannelCount]{ toon._shadingShiftTexture, toon._outlineWidthTexture, toon._uvAnimationMaskTexture };
        RawImageData            arrImage[kMaskChannelCount];
        const RawImageData*     arrSource[kMaskChannelCount]{};
        string                  stem;
        for ( size_t channel = 0; channel < kMaskChannelCount; ++channel )
        {
            if ( arrIndex[channel].has_value() == false || *arrIndex[channel] >= result._listTexture.size() )
                continue;
            const ModelImportTexture& texture = result._listTexture[*arrIndex[channel]];
            if ( texture._bytes.empty() )
                continue; // 읽을 바이트가 없는 텍스처는 `collectSectionTextures` 가 알렸다
            if ( RawImageData::loadImageFromMemory( texture._bytes.data(), texture._bytes.size(), arrImage[channel] ) == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.ToonMaskUndecodable", "glTF '%#': mask image '%#' cannot be decoded", sourcePath.str(), texture._fileStem.c_str() );
                return false;
            }
            arrSource[channel] = &arrImage[channel];
            if ( stem.empty() )
                stem = texture._fileStem;
        }
        RawImageData mask;
        if ( rawTextureFolder.empty() || ToonMaterialDef::packMaskImage( arrSource[0], arrSource[1], arrSource[2], mask ) == false )
            return true;
        ModelImportTexture packed;
        packed._fileStem = stem;
        packed._fileStem.append( "_toonmask" );
        packed._extension = ".png";
        ImageFileWriter::encodePNGRGBA8( mask._bytes, static_cast<uint32>( mask._width ), static_cast<uint32>( mask._height ), packed._bytes );
        if ( packed._bytes.empty() )
            return false; // 인코더가 까닭을 남겼다
        // 채널마다 뜻이 다른 선형 데이터다. 선형인 Data 쓰임에 채널이 따로 노는 BC7 을 쓴다(ORM 의 BC1 은 채널이 색 끝점을 나눠 갖는다).
        AssetImportOverride formatOverride;
        formatOverride._key   = "format";
        formatOverride._value = "\"BC7\"";
        return writeEmbeddedImage( assetPaths, packed, TextureKind::Data, kToonImageGroup, rawTextureFolder, outMaskPath, { formatOverride } );
    }

    bool ModelImportMaterial::readImageBytes( const cgltf_image& image, const AbsolutePath& sourcePath, ModelImportTexture& outTexture )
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
        outTexture._extension  = PathText::getExtension( imagePath.str() );
        outTexture._sourcePath = imagePath.str();
        if ( AssetSourceLocator::readBytes( imagePath, outTexture._bytes ) == false )
        {
            SW_LOG_ERROR_ID( "ModelImport.ImageFileMissing", "glTF '%#': cannot read its image file %#", sourcePath.str(), imagePath.c_str() );
            return false;
        }
        return true;
    }

    const cgltf_material* ModelImportMaterial::findTexturedPBRMaterial( const cgltf_data& data )
    {
        for ( cgltf_size materialIndex = 0; materialIndex < data.materials_count; ++materialIndex )
        {
            const cgltf_material& material = data.materials[materialIndex];
            if ( material.has_pbr_metallic_roughness != 0 && material.pbr_metallic_roughness.base_color_texture.texture != nullptr )
                return &material;
        }
        return nullptr;
    }

    bool ModelImportMaterial::readPBRMaterial( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult )
    {
        const cgltf_material* pMaterial = findTexturedPBRMaterial( data );
        if ( pMaterial == nullptr )
            return true;
        const string rawName = pMaterial->name != nullptr && pMaterial->name[0] != '\0' ? string( pMaterial->name ) : string( "material" );
        return readPBRMaterialValues( *pMaterial, rawName, sourcePath, inoutResult._pbrMaterial );
    }

    bool ModelImportMaterial::readPBRMaterialValues( const cgltf_material& material, const string& rawName, const AbsolutePath& sourcePath, ModelImportPBRMaterial& outPBR )
    {
        const cgltf_pbr_metallic_roughness& pbr = material.pbr_metallic_roughness;
        outPBR._name                            = ModelImportUtil::makeFileStem( rawName.c_str() );
        outPBR._baseColor                       = float4{ pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2], pbr.base_color_factor[3] };
        outPBR._metallic                        = pbr.metallic_factor;
        outPBR._roughness                       = pbr.roughness_factor;
        auto readTexture                        = [&]( const cgltf_texture* pTexture, ModelImportTexture& outTexture, const utf8* pSuffix )
        {
            if ( pTexture == nullptr || pTexture->image == nullptr )
                return true;
            outTexture._fileStem = outPBR._name;
            outTexture._fileStem.append( pSuffix );
            return readImageBytes( *pTexture->image, sourcePath, outTexture );
        };
        const cgltf_texture* pORM          = pbr.metallic_roughness_texture.texture;
        const bool           bTexturesRead = readTexture( pbr.base_color_texture.texture, outPBR._albedo, "_albedo" ) && readTexture( material.normal_texture.texture, outPBR._normal, "_normal" ) && readTexture( pORM, outPBR._orm, "_orm" );
        if ( bTexturesRead == false )
            return false;
        outPBR._normalScale           = material.normal_texture.texture != nullptr ? material.normal_texture.scale : 1.0f;
        const cgltf_texture* pAO      = material.occlusion_texture.texture;
        const bool           bSameORM = pAO != nullptr && pORM != nullptr && pAO->image == pORM->image;
        outPBR._occlusionStrength     = bSameORM ? material.occlusion_texture.scale : 0.0f;
        if ( pAO != nullptr && bSameORM == false )
            SW_LOG_WARNING_ID( "ModelImporter.GlTFOcclusionTextureNot", "glTF '%#': the occlusion texture is not packed with metallic-roughness (ORM) - occlusion is not imported", sourcePath.str() );
        outPBR._bAlphaCutoff = material.alpha_mode == cgltf_alpha_mode_mask ? SW_TRUE : SW_FALSE;
        outPBR._alphaCutoff  = material.alpha_cutoff;
        outPBR._bTwoSided    = material.double_sided != 0 ? SW_TRUE : SW_FALSE;
        if ( material.alpha_mode == cgltf_alpha_mode_blend )
            SW_LOG_WARNING_ID( "ModelImporter.GlTFBlendAlphaOpaque", "glTF '%#': material '%#' is alphaMode BLEND - the PBR material is opaque (no translucent PBR permutation)", sourcePath.str(), outPBR._name.c_str() );
        outPBR._bPresent = SW_TRUE;
        return true;
    }

    bool ModelImportMaterial::writePBRMaterial( const AssetPaths& assetPaths, const ModelImportResult& result, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder )
    {
        const ModelImportPBRMaterial& pbr = result._pbrMaterial;
        if ( pbr._bPresent == SW_FALSE )
            return true;
        string    templateText;
        string    templatePath;
        AssetMeta sourceMeta;
        return AssetImportPathFilter::readSourceMeta( sourcePath, sourceMeta ) && readPBRTemplate( sourcePath, templateText, templatePath ) &&
               writePBRMaterialFile( assetPaths, pbr, pbr._name, templateText, templatePath, sourceMeta, sourcePath, sideFolder );
    }

    bool ModelImportMaterial::readPBRTemplate( const AbsolutePath& sourcePath, string& outTemplateText, string& outTemplatePath )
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

    bool ModelImportMaterial::writePBRMaterialFile( const AssetPaths& assetPaths, const ModelImportPBRMaterial& pbr, string_view fileStem, string_view templateText, string_view templatePath,
                                                    const AssetMeta& sourceMeta, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder )
    {
        const AbsolutePath rawTextureFolder = makeRawTextureFolder( sourcePath );
        if ( rawTextureFolder.empty() )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFNotUnderNo", "glTF '%#' is not under %#/ - there is no texture source folder for its material", sourcePath.str(), ModelImporter::kImportFolder.data() );
            return false;
        }
        const AbsolutePath contentRoot = AssetPaths::findContentRootOf( sourcePath ).value_or( AbsolutePath{} ); // 위 원본 폴더를 찾았으면 뿌리도 있다
        // 텍스처 원본을 꺼내 두고(바이트가 같으면 건드리지 않는다) 텍스처 임포트가 만들 DDS 경로를 머티리얼에 적는다.
        auto writeSource = [&]( const ModelImportTexture& texture, TextureKind kind, string& outAssetPath )
        {
            if ( texture._bytes.empty() )
                return true;
            // 원본이 이미 텍스처 원본 폴더의 파일이면 그대로 가리킨다. 내려받은 에셋은 이미지를 `Content_Raw/<x>/textures/` 에 두므로 같은 이미지를 두 벌 두지 않는다.
            const string importedID = texture._sourcePath.empty() ? string{} : TextureImporter::makeImportedTexturePath( AssetPaths::toContentAssetID( contentRoot, texture._sourcePath ) );
            if ( importedID.empty() == false )
            {
                outAssetPath = importedID;
                return true;
            }
            // 묶음은 쓰임 이름이다 — 같은 바이트를 색과 노멀로 함께 써도 원본이 갈린다.
            return writeEmbeddedImage( assetPaths, texture, kind, getEnumName( kind ), rawTextureFolder, outAssetPath, {} );
        };
        string     albedoPath;
        string     normalPath;
        string     ormPath;
        const bool bSourcesWritten = writeSource( pbr._albedo, TextureKind::Color, albedoPath ) && writeSource( pbr._normal, TextureKind::Normal, normalPath ) &&
                                     writeSource( pbr._orm, TextureKind::ORM, ormPath );
        if ( bSourcesWritten == false )
            return false;

        XMLDocument            document;
        MaterialTemplateEditor editor;
        if ( editor.parse( document, templateText ) == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFPBRMaterialTemplate2", "glTF '%#': the PBR material template is not a material", sourcePath.str() );
            return false;
        }
        editor._root.setAttribute( "name", fileStem );
        auto setAttribute = [&]( MaterialStandardProperty property, const utf8* pAttribute, const string& value )
        { editor.setProperty( MaterialStandardPropertyInfo::getName( property ), pAttribute, value ); };
        setAttribute( MaterialStandardProperty::Color, "defaultValue", ModelImportUtil::formatMaterialColor( pbr._baseColor ) );
        setAttribute( MaterialStandardProperty::Roughness, "defaultValue", ModelImportUtil::formatMaterialNumber( pbr._roughness ) );
        setAttribute( MaterialStandardProperty::Metallic, "defaultValue", ModelImportUtil::formatMaterialNumber( pbr._metallic ) );
        setAttribute( MaterialStandardProperty::NormalScale, "defaultValue", ModelImportUtil::formatMaterialNumber( pbr._normalScale ) );
        setAttribute( MaterialStandardProperty::OcclusionStrength, "defaultValue", ModelImportUtil::formatMaterialNumber( pbr._occlusionStrength ) );
        setAttribute( MaterialStandardProperty::AlphaCutoff, "defaultValue", ModelImportUtil::formatMaterialNumber( pbr._alphaCutoff ) );
        // glTF alphaMode · doubleSided 는 머티리얼의 칸이다(MASK 는 `Mask`, 양면은 컬 없음 + 양면 조명).
        editor.setRenderState( pbr._bAlphaCutoff == SW_TRUE ? "Mask" : "Opaque", pbr._bTwoSided == SW_TRUE );
        setAttribute( MaterialStandardProperty::AlbedoMap, "assetPath", albedoPath );
        setAttribute( MaterialStandardProperty::NormalMap, "assetPath", normalPath );
        setAttribute( MaterialStandardProperty::OrmMap, "assetPath", ormPath );
        if ( editor._bMissingProperty )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFPBRMaterialTemplate3", "glTF '%#': the PBR material template lacks a property the importer fills", sourcePath.str() );
            return false;
        }
        const AbsolutePath materialPath = makeSlotPath( sideFolder, fileStem );
        if ( writeSharedMaterial( assetPaths, document.saveToString(), templateText, templatePath, fileStem, sourceMeta, sourcePath, sideFolder ) == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.FailedWritePBRMaterial", "Failed to write PBR material %#", materialPath.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "ModelImporter.GlTFPBRMaterialAlbedo", "glTF '%#': PBR material %# (albedo%#%#)", sourcePath.str(), materialPath.c_str(), normalPath.empty() ? "" : ", normal", ormPath.empty() ? "" : ", orm" );
        return true;
    }

    bool ModelImportMaterial::writeEmbeddedImage( const AssetPaths& assetPaths, const ModelImportTexture& texture, TextureKind kind, string_view group, const AbsolutePath& rawTextureFolder,
                                                  string& outAssetPath, const vector<AssetImportOverride>& listExtraOverride )
    {
        const AbsolutePath                                logicalPath = rawTextureFolder.join( texture._fileStem ).appendSuffix( texture._extension );
        const AbsolutePath                                contentRoot = AssetPaths::findContentRootOf( logicalPath ).value_or( AbsolutePath{} );
        const optional<AssetImportDigestUtil::SourceSite> site        = AssetImportDigestUtil::findSourceSite( contentRoot, logicalPath, TextureImporter::kImportFolder );
        if ( site.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.EmbeddedImageNotUnderTextures", "'%#' is not under %#/ - there is no shared source folder for its embedded image", logicalPath.str(), TextureImporter::kImportFolder.data() );
            return false;
        }
        const string       key     = ImportedAssetStore::makeKey( texture._bytes.data(), texture._bytes.size(), string_view{} );
        const AbsolutePath rawPath = TextureImportConfig::makeSharedSourcePath( site->makeSourceDomainFolder(), group, key, texture._extension );
        // 쓰임은 새 서술에 선언한다. 예외 값은 JSON 값 글이라 쓰임 이름을 따옴표로 두른다(`AssetImportOverride::_value`).
        StringBuilder<constant::buffer::kMax64> kindValue;
        kindValue.appendFormat( "\"%#\"", getEnumName( kind ) );
        AssetImportOverride kindOverride;
        kindOverride._key   = string( TextureImportConfig::kKindKey );
        kindOverride._value = kindValue.toString();
        vector<AssetImportOverride> listOverride{ kindOverride };
        listOverride.insert( listOverride.end(), listExtraOverride.begin(), listExtraOverride.end() );
        if ( ImportedAssetStore::writeSourceIfAbsent( assetPaths, rawPath, texture._bytes.data(), texture._bytes.size(), listOverride ) == false )
            return false;
        outAssetPath = TextureImporter::makeImportedTexturePath( AssetPaths::toContentAssetID( contentRoot, rawPath.str() ) );
        return true;
    }

    bool ModelImportMaterial::makeSharedMaterialText( string_view fullText, string_view templateText, string_view templatePath, SharedMaterialText& outShared )
    {
        string deltaText;
        if ( DataInheritance::makeDelta( fullText, templateText, MaterialXML::makeInheritanceSchema(), templatePath, deltaText ) == false )
            return false;
        XMLDocument document;
        if ( document.parse( deltaText ) == false )
            return false;
        const XMLNode root = document.getRoot( "MaterialDef" );
        if ( root.isValid() == false )
            return false;
        // 이름은 슬롯의 것이라 키에서 뺀다 — 값이 같으면 이름이 달라도 한 파일이다.
        root.setAttribute( "name", "" );
        const string nameless = document.saveToString();
        // 설정 글에 임포터 판을 섞는다 — 판이 바뀌면 결과 바이트가 바뀌므로 옛 판의 같은 키 파일과 부딪히지 않는다(언리얼 DDC 키의 판 GUID 자리).
        StringBuilder<constant::buffer::kMax32> paramsText;
        paramsText.appendFormat( "importer=%#", static_cast<uint64>( ModelImportUtil::kImporterVersion ) );
        outShared._key = ImportedAssetStore::makeKey( nameless.data(), nameless.size(), paramsText.view() );
        root.setAttribute( "name", string_view{ outShared._key } );
        outShared._text = document.saveToString();
        return true;
    }

    string ModelImportMaterial::makeSlotMaterialText( string_view fileStem, string_view sharedAssetID )
    {
        XMLDocument                  document;
        const XMLNode                root           = document.appendRoot( "MaterialDef" );
        constexpr AssetFormatVersion kFormatVersion = Material::kAssetType._formatVersion; // 상수로 읽는다 - 칸을 직접 쓰면 Engine 이 내보내지 않는 접미사 표까지 링크한다
        AssetXMLFormat::writeXMLVersion( root, kFormatVersion );
        root.setAttribute( "name", fileStem );
        root.setAttribute( "_base", sharedAssetID );
        return document.saveToString();
    }

    bool ModelImportMaterial::writeSharedMaterial( const AssetPaths& assetPaths, string_view fullText, string_view templateText, string_view templatePath, string_view fileStem, const AssetMeta& sourceMeta,
                                                   const AbsolutePath& sourcePath, const AbsolutePath& sideFolder )
    {
        const AbsolutePath slotPath = makeSlotPath( sideFolder, fileStem );
        // 원본 `.meta` 가 이 슬롯을 손 머티리얼로 바꿨으면(`_listMaterialRemap`, 유니티 externalObjects) 슬롯이 그 머티리얼을 가리키고 만든 값은 쓰지 않는다.
        const AssetMaterialRemap* pRemap = VectorUtil::findIf( sourceMeta._listMaterialRemap, [fileStem]( const AssetMaterialRemap& remap )
        { return string_view{ remap._slot } == fileStem; } );
        if ( pRemap != nullptr )
            return ImportedAssetStore::writeResultText( slotPath, makeSlotMaterialText( fileStem, pRemap->_material ) );

        SharedMaterialText shared;
        if ( makeSharedMaterialText( fullText, templateText, templatePath, shared ) == false )
            return false;
        const AbsolutePath domain = ImportedAssetStore::findDomainFolder( AssetPaths::findContentRootOf( sourcePath ).value_or( AbsolutePath{} ), sourcePath );
        if ( domain.empty() )
        {
            SW_LOG_ERROR_ID( "ModelImporter.MaterialSourceNotUnderRaw", "'%#' is not under %#/ - there is no shared store for its material", sourcePath.str(), ModelImporter::kImportFolder.data() );
            return false;
        }
        const AbsolutePath sharedPath = ImportedAssetStore::makeStorePath( domain, kSharedMaterialKind, shared._key, ".material" );
        if ( ImportedAssetStore::writeIfAbsent( sharedPath, shared._text.data(), shared._text.size() ) == false )
            return false;
        // 손 데이터(씬 · 프리팹)가 부르는 슬롯 주소는 그대로 둔다 — 값은 공유 파일 한 벌이고 슬롯 파일은 그것을 가리키는 한 줄이다(언리얼 Redirector · 덮어쓰기 없는 Material Instance).
        return ImportedAssetStore::writeResultText( slotPath, makeSlotMaterialText( fileStem, assetPaths.toAssetID( sharedPath ) ) );
    }

    AbsolutePath ModelImportMaterial::makeSlotPath( const AbsolutePath& sideFolder, string_view fileStem )
    {
        StringBuilder<constant::buffer::kMax256> fileNameBuilder;
        fileNameBuilder.appendFormat( "%#.material", fileStem );
        return ModelImporter::makeImportedMaterialFolder( sideFolder ).join( fileNameBuilder.view() );
    }

    string ModelImportMaterial::findSharedMaterial( const AbsolutePath& sideFolder, string_view fileStem )
    {
        const AbsolutePath slotPath = makeSlotPath( sideFolder, fileStem );
        string             text;
        XMLDocument        document;
        if ( FileUtil::readTextFile( slotPath, text ).has_value() == false || document.parse( text ) == false )
            return {};
        return string( document.getRoot( "MaterialDef" ).getAttributeText( "_base" ) );
    }

    AbsolutePath ModelImportMaterial::makeRawTextureFolder( const AbsolutePath& sourcePath )
    {
        // 모델 원본과 같은 도메인의 텍스처 원본 자리다(`Content_Raw/<x>/models/<y>.glb` → `Content_Raw/<x>/textures/<y>`).
        const optional<AbsolutePath>                      contentRoot = AssetPaths::findContentRootOf( sourcePath );
        const optional<AssetImportDigestUtil::SourceSite> site        = contentRoot.has_value() ? AssetImportDigestUtil::findSourceSite( *contentRoot, sourcePath, ModelImporter::kImportFolder ) : nullopt;
        if ( site.has_value() == false )
            return {};
        return site->makeSourceDomainFolder().join( TextureImporter::kImportFolder ).join( PathText::removeExtension( site->_relativePath ) );
    }
} // namespace sw::editor
