/**
 * @file ModelImportVrm.cpp
 * @brief 모델 임포트의 VRM 아바타 정보(humanoid · 표정 · 스프링 본 · 1인칭) 읽기와 얼굴 리그(`.facial.xml`) · 후처리 리그(`.rig.xml`) 쓰기입니다.
 * @details 값의 해석은 `VrmAvatarDef`, 런타임 형식으로 옮기기도 `VrmAvatarDef`(`makeFacialRigXML` · `makeSpringRigXML`) 가 합니다.
 */
#include "pch.h"

#include "Editor/Common/Asset/ModelImport/ModelImportVrm.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/ImportedAssetStore.h"
#include "Editor/Common/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Common/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/ModelImport/VrmAvatarDef.h"

#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Object/Component/ComponentStableKey.h"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

namespace sw::editor
{
    namespace
    {
        struct ModelImportVrmInternal
        {
            /** @brief 스켈레톤에 없는 본 이름을 한 번씩 모읍니다. 빈 이름(월드 기준)은 건너뜁니다. */
            static void collectMissingBone( const Skeleton& skeleton, const string& bone, vector<string>& inoutListMissing )
            {
                if ( bone.empty() || skeleton.findBoneIndex( hashed_string( bone ) ).has_value() )
                    return;
                VectorUtil::addUnique( inoutListMissing, bone );
            }

            /**
             * @brief 프리팹 `_listComponent` 에 컴포넌트 원소 하나(`_componentName` · 고정 지역 id `_localID` · `_bActive` 까지)를 더합니다.
             * @details 지역 id 는 목록 순번 + 1 이다 — 다시 임포트해도 같은 바이트이고, 부착 키(`ComponentStableKey::formatKey`)가 이 값을 가리킨다.
             */
            static XMLNode appendComponent( const XMLNode& listComponent, const utf8* pTypeName )
            {
                uint64 localID = 1;
                for ( XMLNode child = listComponent.findChild(); child.isValid(); child = child.findNextSibling() )
                {
                    ++localID;
                }
                const XMLNode component = listComponent.appendChild( pTypeName );
                component.appendAttribute( "_componentName", pTypeName );
                component.appendAttribute( "_localID", string_view{ to_string( localID ) } );
                component.appendAttribute( "_bActive", "true" );
                return component;
            }

            static string joinNames( const vector<string>& listName )
            {
                StringBuilder<constant::buffer::kMax1024> joined;
                for ( const string& name : listName )
                {
                    joined.appendFormat( "%#%#", joined.size() == 0 ? "" : ", ", name );
                }
                return string( joined.view() );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void ModelImportVrm::populateVrmGltfNames( const cgltf_data& data, VrmGltfNames& outNames )
    {
        outNames = VrmGltfNames{};
        outNames._listNodeName.reserve( data.nodes_count );
        outNames._listNodeMesh.reserve( data.nodes_count );
        outNames._listNodeChild.resize( data.nodes_count );
        for ( cgltf_size nodeIndex = 0; nodeIndex < data.nodes_count; ++nodeIndex )
        {
            const cgltf_node& node = data.nodes[nodeIndex];
            outNames._listNodeName.push_back( ModelImportUtil::makeNodeName( data, node ) );
            outNames._listNodeMesh.push_back( node.mesh != nullptr ? static_cast<int32>( node.mesh - data.meshes ) : -1 );
            for ( cgltf_size childIndex = 0; childIndex < node.children_count; ++childIndex )
            {
                if ( node.children[childIndex] != nullptr )
                    outNames._listNodeChild[nodeIndex].push_back( static_cast<uint32>( node.children[childIndex] - data.nodes ) );
            }
        }
        outNames._listMeshName.reserve( data.meshes_count );
        outNames._listMeshMorphName.resize( data.meshes_count );
        for ( cgltf_size meshIndex = 0; meshIndex < data.meshes_count; ++meshIndex )
        {
            const cgltf_mesh& mesh = data.meshes[meshIndex];
            outNames._listMeshName.push_back( ModelImportUtil::makeMeshName( data, mesh ) );
            // 모프 가중치 커브(readMorphWeightCurves)와 같이 첫 프리미티브의 타깃 수가 메시의 타깃 수다(glTF 는 프리미티브마다 같은 수를 요구한다).
            const cgltf_size targetCount = mesh.primitives_count > 0 ? mesh.primitives[0].targets_count : 0;
            for ( cgltf_size targetIndex = 0; targetIndex < targetCount; ++targetIndex )
            {
                outNames._listMeshMorphName[meshIndex].push_back( string( ModelImportUtil::makeMorphTargetName( &mesh, targetIndex ).c_str() ) );
            }
        }
    }

    bool ModelImportVrm::readVrmAvatar( const cgltf_data& data, string_view sourcePath, ModelImportResult& inoutResult )
    {
        inoutResult._avatar = VrmAvatarDef{};
        inoutResult._listIgnoredAvatarKey.clear();
        if ( data.json == nullptr || data.json_size == 0 )
            return true;
        JSONDocument document{ TextCase::Exact }; // glTF · VRM 키는 명세대로 철자 그대로다
        if ( document.parse( string_view( data.json, data.json_size ) ) == false )
            return true; // cgltf 가 이미 읽은 JSON 이다 — 못 읽으면 VRM 이 아닌 것으로 본다(readToonMaterials 와 같다)
        const JSONValue extensions = document.getRoot().get( "extensions" );
        const JSONValue vrm0       = extensions.isObject() ? extensions.get( "VRM" ) : JSONValue{};
        const JSONValue vrm1       = extensions.isObject() ? extensions.get( "VRMC_vrm" ) : JSONValue{};
        if ( vrm0.isObject() == false && vrm1.isObject() == false )
            return true;

        VrmGltfNames names;
        populateVrmGltfNames( data, names );
        expected<VrmAvatarDef> avatar = vrm1.isObject() ? VrmAvatarDef::readVrm1Avatar( vrm1, extensions.get( "VRMC_springBone" ), names, &inoutResult._listIgnoredAvatarKey )
                                                        : VrmAvatarDef::readVrm0Avatar( vrm0, names, &inoutResult._listIgnoredAvatarKey );
        if ( avatar.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.VRM", "VRM '%#': %#", sourcePath, avatar.error() );
            return false;
        }
        inoutResult._avatar = std::move( *avatar );
        return true;
    }

    void ModelImportVrm::warnMissingAvatarBones( const ModelImportResult& result, string_view sourcePath )
    {
        using Internal = ModelImportVrmInternal;
        if ( result._avatar.isEmpty() || result._bSkinned == SW_FALSE )
            return;
        const Skeleton& skeleton = result._skeleton;
        vector<string>  listMissing;
        for ( const VrmHumanBone& bone : result._avatar._listHumanBone )
        {
            Internal::collectMissingBone( skeleton, bone._bone, listMissing );
        }
        for ( const VrmSpring& spring : result._avatar._listSpring )
        {
            Internal::collectMissingBone( skeleton, spring._centerBone, listMissing );
            for ( const VrmSpringJoint& joint : spring._listJoint )
            {
                Internal::collectMissingBone( skeleton, joint._bone, listMissing );
            }
        }
        for ( const VrmSpringCollider& collider : result._avatar._listCollider )
        {
            Internal::collectMissingBone( skeleton, collider._bone, listMissing );
        }
        Internal::collectMissingBone( skeleton, result._avatar._firstPersonBone, listMissing );
        if ( listMissing.empty() == false )
            SW_LOG_WARNING_ID( "ModelImporter.VRMAvatarNamesNodes", "VRM '%#': avatar names nodes that are not skin joints (%# bones): %#", sourcePath, listMissing.size(), Internal::joinNames( listMissing ).c_str() );
    }

    bool ModelImportVrm::writesFacialRig( const ModelImportResult& result )
    {
        return result._bSkinned != SW_FALSE && result._avatar.hasFacialRig();
    }

    bool ModelImportVrm::writesSpringRig( const ModelImportResult& result )
    {
        return result._bSkinned != SW_FALSE && result._avatar.hasSpringRig( result._skeleton );
    }

    bool ModelImportVrm::writeVrmAvatar( const ModelImportResult& result, string_view sourcePath, const AbsolutePath& sideFolder, string_view stem )
    {
        using Internal = ModelImportVrmInternal;
        if ( result._avatar.isEmpty() )
            return true;
        if ( result._listIgnoredAvatarKey.empty() == false )
            SW_LOG_WARNING_ID( "ModelImporter.VRMAvatarValuesNot", "VRM '%#': avatar values that are not imported (ignored): %#", sourcePath, Internal::joinNames( result._listIgnoredAvatarKey ).c_str() );
        StringBuilder<constant::buffer::kMax256> fileNameBuilder;
        SW_LOG_INFO_ID( "ModelImporter.VRMAvatarHumanBones", "VRM '%#': avatar with %# human bones, %# expressions, %# springs", sourcePath, result._avatar._listHumanBone.size(),
                        result._avatar._listExpression.size(), result._avatar._listSpring.size() );

        // 런타임이 읽는 형식만 쓴다 — 표정은 얼굴 리그, 스프링 본은 후처리 리그(VrmRuntimeAssets). humanoid 본 표 · 1인칭은 읽는 런타임이 생길 때 형식을 정한다.
        vector<string> listNotConverted;
        if ( writesFacialRig( result ) )
        {
            fileNameBuilder.clear();
            fileNameBuilder.appendFormat( "%#%#", stem, FacialRig::kExtension );
            const AbsolutePath facialPath = sideFolder.join( fileNameBuilder.view() );
            // 얼굴 리그는 칸 이름을 손으로 적어 쓴다(FacialRig 칸은 private 이라 리플렉션 쓰기에 넘길 객체가 없다) — 쓰기 전에 런타임 읽기로 다시 읽어 이름이 어긋나면 임포트를 멈춘다.
            const string facialText = result._avatar.makeFacialRigXML( &listNotConverted );
            FacialRig    facialCheck;
            if ( facialCheck.loadFromDetachedText( facialText, facialPath.str() ) == false )
                return false; // 읽기가 까닭을 남겼다
            if ( ImportedAssetStore::writeResultText( facialPath, facialText ) == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.FailedWriteFacialRig", "Failed to write facial rig %#", facialPath.c_str() );
                return false;
            }
            SW_LOG_INFO_ID( "ModelImporter.VRMExpressions", "VRM '%#': expressions -> %#", sourcePath, facialPath.c_str() );
        }
        if ( writesSpringRig( result ) )
        {
            fileNameBuilder.clear();
            fileNameBuilder.appendFormat( "%#%#", stem, RigAsset::kExtension );
            const AbsolutePath rigPath    = sideFolder.join( fileNameBuilder.view() );
            const string       springText = result._avatar.makeSpringRigXML( result._skeleton, &listNotConverted );
            RigAsset           springCheck;
            if ( springCheck.loadFromDetachedText( springText, rigPath.str() ) == false )
                return false; // 읽기가 까닭을 남겼다
            if ( ImportedAssetStore::writeResultText( rigPath, springText ) == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.FailedWriteSpringRig", "Failed to write spring rig %#", rigPath.c_str() );
                return false;
            }
            SW_LOG_INFO_ID( "ModelImporter.VRMSprings", "VRM '%#': springs -> %#", sourcePath, rigPath.c_str() );
        }
        if ( listNotConverted.empty() == false )
            SW_LOG_WARNING_ID( "ModelImporter.VRMAvatarValuesRuntime", "VRM '%#': avatar values the runtime formats cannot hold (not converted): %#", sourcePath, Internal::joinNames( listNotConverted ).c_str() );
        return true;
    }

    vector<MeshSection> ModelImportVrm::makeMeshSections( const vector<ModelImportSection>& listSection )
    {
        vector<MeshSection> listMeshSection;
        listMeshSection.reserve( listSection.size() );
        for ( const ModelImportSection& section : listSection )
        {
            listMeshSection.push_back( MeshSection{ hashed_string( section._sectionName ), section._firstIndex, section._indexCount, section._personVisibility,
                                                    hashed_string( section._sourceMaterial ), hashed_string( section._sourceNode ) } );
        }
        return listMeshSection;
    }

    bool ModelImportVrm::writeSectionPrefab( const AssetPaths& assetPaths, const ModelImportResult& result, const AbsolutePath& meshPath, const AbsolutePath& sideFolder, string_view stem )
    {
        using Internal = ModelImportVrmInternal;
        if ( result._listSection.empty() )
            return true;
        const bool bSkinned       = result._bSkinned != SW_FALSE;
        auto       getAssetPathOf = [&]( string_view extension )
        {
            StringBuilder<constant::buffer::kMax256> nameBuilder;
            nameBuilder.appendFormat( "%#%#", stem, extension );
            return assetPaths.toAssetID( sideFolder.join( nameBuilder.view() ) );
        };
        // 임포트가 쓰는 프리팹은 공유 머티리얼을 바로 가리킨다 — 같은 값의 구간이 머티리얼 객체 하나를 나눠 쓴다(인스턴스 값은 `MaterialInstance` 사본에 있어 섞이지 않는다).
        bool bMissingMaterial = false;
        auto getMaterialOf    = [&]( const ModelImportSection& section )
        {
            string shared    = ModelImportMaterial::findSharedMaterial( sideFolder, section._fileStem );
            bMissingMaterial = bMissingMaterial || shared.empty();
            return shared;
        };
        const string meshID       = assetPaths.toAssetID( meshPath );
        const string skeletonPath = getAssetPathOf( Skeleton::kExtension );

        // 문서 트리로 만들어 엔진 XML 서식으로 저장한다(이스케이프는 문서가 한다) — 저장소의 엔진 형식 파일은 바이트 그대로 왕복해야 한다(XMLAssetMerge).
        // 컴포넌트는 살아 있는 객체로 짓지 않는다: 세터(`setMeshID` · `setRigPath` · `setFacialRigPath`)가 방금 쓴 곁 에셋을 바로 읽어, 임포트가 끝나기 전에 읽기 오류를 남긴다.
        // 판 · 루트 칸은 엔진 상수와 루트 칸 형식으로 쓴다(`PrefabAsset::writeXMLSource` 와 같은 값).
        XMLDocument                  prefabDocument;
        const XMLNode                prefab         = prefabDocument.appendRoot( "Prefab" );
        constexpr AssetFormatVersion kFormatVersion = PrefabAsset::kAssetType._formatVersion; // 상수로 읽는다 - 칸을 직접 쓰면 Engine 이 내보내지 않는 접미사 표까지 링크한다
        AssetXMLFormat::writeXMLVersion( prefab, kFormatVersion );
        XMLFields::writeProperties( prefab, PrefabRootParams{ string( stem ) } );
        const XMLNode gameObject = prefab.appendChild( "GameObject" );
        gameObject.appendAttribute( kSchemaVersionKey, kObjectReflectedSchemaVersion );
        gameObject.appendAttribute( "_name", stem );
        gameObject.appendAttribute( "_bActive", "true" );
        const XMLNode listComponent = gameObject.appendChild( "_listComponent" );

        // 주 컴포넌트(스킨드는 스켈레탈 메시, 아니면 메시)가 첫 구간을 그리고, 나머지 구간은 같은 메시 객체를 빌려 그린다(MeshSectionComponent). 구간 컴포넌트는 주 컴포넌트에 붙어 따라 움직인다.
        const utf8*               pMainType = bSkinned ? "SkeletalMeshComponent" : "MeshComponent";
        const string              mainRef   = ComponentStableKey::formatKey( 1 ); // 주 컴포넌트는 목록의 첫 원소다(`appendComponent` 의 지역 id)
        const ModelImportSection& first     = result._listSection.front();
        const XMLNode             mainMesh  = Internal::appendComponent( listComponent, pMainType );
        mainMesh.appendAttribute( "_meshID", string_view{ meshID } );
        mainMesh.appendAttribute( "_materialPath", string_view{ getMaterialOf( first ) } );
        mainMesh.appendAttribute( "_sectionName", string_view{ first._sectionName } );
        if ( bSkinned )
            mainMesh.appendAttribute( "_skeletonPath", string_view{ skeletonPath } );
        for ( size_t index = 1; index < result._listSection.size(); ++index )
        {
            const ModelImportSection& section     = result._listSection[index];
            const XMLNode             meshSection = Internal::appendComponent( listComponent, "MeshSectionComponent" );
            meshSection.appendAttribute( "_attachComponent", string_view{ mainRef } );
            meshSection.appendAttribute( "_materialPath", string_view{ getMaterialOf( section ) } );
            meshSection.appendAttribute( "_sectionName", string_view{ section._sectionName } );
        }
        if ( writesFacialRig( result ) )
            Internal::appendComponent( listComponent, "FacialAnimationComponent" ).appendAttribute( "_facialRigPath", string_view{ getAssetPathOf( FacialRig::kExtension ) } );
        if ( writesSpringRig( result ) )
            Internal::appendComponent( listComponent, "PoseModifierComponent" ).appendAttribute( "_rigPath", string_view{ getAssetPathOf( RigAsset::kExtension ) } );

        if ( bMissingMaterial )
        {
            SW_LOG_ERROR_ID( "ModelImporter.SectionMaterialMissing", "Section prefab of '%#': a section material was not written", meshPath.str() );
            return false;
        }
        StringBuilder<constant::buffer::kMax256> prefabNameBuilder;
        prefabNameBuilder.appendFormat( "%#.prefab.xml", stem );
        const AbsolutePath prefabPath = sideFolder.join( prefabNameBuilder.view() );
        const bool         bWritten   = ImportedAssetStore::writeResultText( prefabPath, prefabDocument.saveToString() );
        if ( bWritten == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.FailedWriteCharacterPrefab", "Failed to write section prefab %#", prefabPath.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "ModelImporter.ModelCharacterPrefabSections", "Model '%#': prefab with %# sections -> %#", meshPath.str(), result._listSection.size(), prefabPath.c_str() );
        return true;
    }

    bool ModelImportVrm::containsVrmExtension( const vector<uint8>& bytes )
    {
        const string_view text( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
        return StringUtil::contains( text, "\"VRM\"" ) || StringUtil::contains( text, "VRMC_vrm" );
    }
} // namespace sw::editor
