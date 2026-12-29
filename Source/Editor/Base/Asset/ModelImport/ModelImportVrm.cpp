/**
 * @file ModelImportVrm.cpp
 * @brief 모델 임포트의 VRM 아바타 정보(humanoid · 표정 · 스프링 본 · 1인칭) 읽기와 얼굴 리그(`.facial.xml`) · 후처리 리그(`.rig.xml`) 쓰기입니다.
 * @details 값의 해석은 `VrmAvatarDef`, 런타임 형식으로 옮기기도 `VrmAvatarDef`(`makeFacialRigXML` · `makeSpringRigXML`) 가 합니다.
 */
#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ModelImportVrm.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Asset/ModelImport/VrmAvatarDef.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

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
            static XMLNode appendComponent( const XMLNode& listComponent, const TypeInfo& type )
            {
                const uint64  localID   = uint64{ listComponent.children().count() } + 1;
                const XMLNode component = listComponent.appendChild( type._name.c_str() );
                component.setAttribute( Component::kComponentNameKey, type._name.c_str() );
                component.setAttribute( Component::kLocalIDKey, string_view{ to_string( localID ) } );
                component.setAttribute( Component::kActiveKey, "true" );
                return component;
            }

            /** @brief 컴포넌트 원소에 형식 @p type 의 칸 @p pProperty 를 씁니다. 형식에 없는 칸이면 치명 오류다(`TypeInfo::requireCodeProperty`) — 이름이 바뀐 칸을 옛 이름으로 쓰지 않는다. */
            static void setProperty( const XMLNode& component, const TypeInfo& type, const utf8* pProperty, string_view value )
            {
                component.setAttribute( type.requireCodeProperty( hashed_string( pProperty ) )._name.c_str(), value );
            }

            /** @brief cgltf 데이터에서 glTF 번호 → 엔진 이름 테이블을 채웁니다(노드는 `makeNodeName`, 모프 타깃은 `makeMorphTargetName`). */
            static void populateVrmGltfNames( const cgltf_data& data, VrmAvatarDef::GltfNames& outNames )
            {
                outNames = VrmAvatarDef::GltfNames{};
                outNames._listNodeName.reserve( data.nodes_count );
                outNames._listNodeMesh.reserve( data.nodes_count );
                outNames._listNodeChild.resize( data.nodes_count );
                for ( cgltf_size nodeIndex = 0; nodeIndex < data.nodes_count; ++nodeIndex )
                {
                    const cgltf_node& node = data.nodes[nodeIndex];
                    outNames._listNodeName.push_back( ModelImportUtil::makeNodeName( data, node ) );
                    outNames._listNodeMesh.push_back( node.mesh != nullptr ? static_cast<int32>( node.mesh - data.meshes ) : int32{ constant::invalid_index::kInt32 } );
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
        };
    } // namespace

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

        VrmAvatarDef::GltfNames names;
        ModelImportVrmInternal::populateVrmGltfNames( data, names );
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
        for ( const VrmAvatarDef::HumanBone& bone : result._avatar._listHumanBone )
        {
            Internal::collectMissingBone( skeleton, bone._bone, listMissing );
        }
        for ( const VrmAvatarDef::Spring& spring : result._avatar._listSpring )
        {
            Internal::collectMissingBone( skeleton, spring._centerBone, listMissing );
            for ( const VrmAvatarDef::Spring::Joint& joint : spring._listJoint )
            {
                Internal::collectMissingBone( skeleton, joint._bone, listMissing );
            }
        }
        for ( const VrmAvatarDef::SpringCollider& collider : result._avatar._listCollider )
        {
            Internal::collectMissingBone( skeleton, collider._bone, listMissing );
        }
        Internal::collectMissingBone( skeleton, result._avatar._firstPersonBone, listMissing );
        if ( listMissing.empty() == false )
            SW_LOG_WARNING_ID( "ModelImporter.VRMAvatarNamesNodes", "VRM '%#': avatar names nodes that are not skin joints (%# bones): %#", sourcePath, listMissing.size(), StringUtil::join( listMissing, ", " ) );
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
        if ( result._avatar.isEmpty() )
            return true;
        if ( result._listIgnoredAvatarKey.empty() == false )
            SW_LOG_WARNING_ID( "ModelImporter.VRMAvatarValuesNot", "VRM '%#': avatar values that are not imported (ignored): %#", sourcePath, StringUtil::join( result._listIgnoredAvatarKey, ", " ) );
        SW_LOG_INFO_ID( "ModelImporter.VRMAvatarHumanBones", "VRM '%#': avatar with %# human bones, %# expressions, %# springs", sourcePath, result._avatar._listHumanBone.size(),
                        result._avatar._listExpression.size(), result._avatar._listSpring.size() );

        // 런타임이 읽는 형식만 쓴다 — 표정은 얼굴 리그, 스프링 본은 후처리 리그(`VrmAvatarDef::makeSpringRigXML`). humanoid 본 표 · 1인칭은 읽는 런타임이 생길 때 형식을 정한다.
        vector<string> listNotConverted;
        if ( writesFacialRig( result ) )
        {
            const AbsolutePath facialPath = ModelImportUtil::makeSidePath( sideFolder, stem, FacialRig::kExtension );
            // 얼굴 리그는 칸 이름을 손으로 적어 쓴다(FacialRig 칸은 private 이라 리플렉션 쓰기에 넘길 객체가 없다) — 쓰기 전에 런타임 읽기로 다시 읽어 이름이 어긋나면 임포트를 멈춘다.
            const string facialText = result._avatar.makeFacialRigXML( &listNotConverted );
            FacialRig    facialCheck;
            if ( facialCheck.loadFromDetachedText( facialText, facialPath.str() ) == false )
                return false; // 읽기가 까닭을 남겼다
            if ( FileUtil::writeFile( facialPath, facialText ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.FailedWriteFacialRig", "Failed to write facial rig %#", facialPath.c_str() );
                return false;
            }
            SW_LOG_INFO_ID( "ModelImporter.VRMExpressions", "VRM '%#': expressions -> %#", sourcePath, facialPath.c_str() );
        }
        if ( writesSpringRig( result ) )
        {
            const AbsolutePath rigPath    = ModelImportUtil::makeSidePath( sideFolder, stem, RigAsset::kExtension );
            const string       springText = result._avatar.makeSpringRigXML( result._skeleton, &listNotConverted );
            RigAsset           springCheck;
            if ( springCheck.loadFromDetachedText( springText, rigPath.str() ) == false )
                return false; // 읽기가 까닭을 남겼다
            if ( FileUtil::writeFile( rigPath, springText ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.FailedWriteSpringRig", "Failed to write spring rig %#", rigPath.c_str() );
                return false;
            }
            SW_LOG_INFO_ID( "ModelImporter.VRMSprings", "VRM '%#': springs -> %#", sourcePath, rigPath.c_str() );
        }
        if ( listNotConverted.empty() == false )
            SW_LOG_WARNING_ID( "ModelImporter.VRMAvatarValuesRuntime", "VRM '%#': avatar values the runtime formats cannot hold (not converted): %#", sourcePath, StringUtil::join( listNotConverted, ", " ) );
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
        const bool bSkinned    = result._bSkinned != SW_FALSE;
        const auto toReference = [&assetPaths]( const AbsolutePath& outputPath )
        { return AssetIndex::makeIndexedReferenceText( ModelImporter::recordOutputIdentity( assetPaths, outputPath ) ); };
        const auto getSideReferenceOf = [&]( string_view extension )
        { return toReference( ModelImportUtil::makeSidePath( sideFolder, stem, extension ) ); };
        const auto getMaterialOf = [&]( const ModelImportSection& section )
        { return toReference( ModelImportMaterial::makeSlotPath( sideFolder, section._fileStem ) ); }; // 구간 머티리얼은 앞에서 썼다(`writeMaterialSections`)

        // 문서 트리로 만들어 엔진 XML 서식으로 저장한다(이스케이프는 문서가 한다) — 저장소의 엔진 형식 파일은 바이트 그대로 왕복해야 한다(XMLAssetMerge).
        // 컴포넌트는 살아 있는 객체로 짓지 않는다: 세터(`setMeshID` · `setRigPath` · `setFacialRigPath`)가 방금 쓴 곁 에셋을 바로 읽어, 임포트가 끝나기 전에 읽기 오류를 남긴다.
        // 판 · 루트 칸은 엔진 상수와 루트 칸 형식으로 쓴다(`PrefabAsset::writeXMLSource` 와 같은 값).
        XMLDocument                  prefabDocument;
        const XMLNode                prefab         = prefabDocument.appendRoot( "Prefab" );
        constexpr AssetFormatVersion kFormatVersion = PrefabAsset::kAssetType._formatVersion; // 상수로 읽는다 - 칸을 직접 쓰면 Engine 이 내보내지 않는 접미사 표까지 링크한다
        AssetXMLFormat::writeXMLVersion( prefab, kFormatVersion );
        XMLFields::writeProperties( prefab, PrefabRootParams{ string( stem ) } );
        const XMLNode gameObject = prefab.appendChild( "GameObject" );
        gameObject.setAttribute( kSchemaVersionKey, kObjectReflectedSchemaVersion );
        gameObject.setAttribute( GameObject::kNameKey, stem );
        gameObject.setAttribute( GameObject::kActiveKey, "true" );
        const XMLNode listComponent = gameObject.appendChild( GameObject::kComponentListKey );

        // 주 컴포넌트(스킨드는 스켈레탈 메시, 아니면 메시)가 첫 구간을 그리고, 나머지 구간은 같은 메시 객체를 빌려 그린다(MeshSectionComponent). 구간 컴포넌트는 주 컴포넌트에 붙어 따라 움직인다.
        const TypeInfo&           mainType = bSkinned ? *SkeletalMeshComponent::StaticType() : *MeshComponent::StaticType();
        const string              mainRef  = ComponentStableKey::formatKey( 1 ); // 주 컴포넌트는 목록의 첫 원소다(`appendComponent` 의 지역 id)
        const ModelImportSection& first    = result._listSection.front();
        const XMLNode             mainMesh = Internal::appendComponent( listComponent, mainType );
        Internal::setProperty( mainMesh, mainType, "_meshID", string_view{ toReference( meshPath ) } );
        Internal::setProperty( mainMesh, mainType, "_materialPath", string_view{ getMaterialOf( first ) } );
        Internal::setProperty( mainMesh, mainType, "_sectionName", string_view{ first._sectionName } );
        if ( bSkinned )
            Internal::setProperty( mainMesh, mainType, "_skeletonPath", string_view{ toReference( ModelImporter::makeImportedSkeletonPath( sideFolder, stem ) ) } );
        const TypeInfo& sectionType = *MeshSectionComponent::StaticType();
        for ( size_t index = 1; index < result._listSection.size(); ++index )
        {
            const ModelImportSection& section     = result._listSection[index];
            const XMLNode             meshSection = Internal::appendComponent( listComponent, sectionType );
            meshSection.setAttribute( SceneComponent::kAttachComponentKey, string_view{ mainRef } );
            Internal::setProperty( meshSection, sectionType, "_materialPath", string_view{ getMaterialOf( section ) } );
            Internal::setProperty( meshSection, sectionType, "_sectionName", string_view{ section._sectionName } );
        }
        if ( writesFacialRig( result ) )
        {
            const TypeInfo& facialType = *FacialAnimationComponent::StaticType();
            Internal::setProperty( Internal::appendComponent( listComponent, facialType ), facialType, "_facialRigPath", string_view{ getSideReferenceOf( FacialRig::kExtension ) } );
        }
        if ( writesSpringRig( result ) )
        {
            const TypeInfo& modifierType = *PoseModifierComponent::StaticType();
            Internal::setProperty( Internal::appendComponent( listComponent, modifierType ), modifierType, "_rigPath", string_view{ getSideReferenceOf( RigAsset::kExtension ) } );
        }

        const AbsolutePath prefabPath = ModelImportUtil::makeSidePath( sideFolder, stem, ".prefab.xml" );
        const bool         bWritten   = FileUtil::writeFile( prefabPath, prefabDocument.saveToString() ).has_value();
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
