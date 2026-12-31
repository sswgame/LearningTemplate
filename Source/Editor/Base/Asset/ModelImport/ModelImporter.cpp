/**
 * @file ModelImporter.cpp
 * @brief 모델 임포트에서 스킨드 모델과 클립 읽기, 공개 API(`ModelImporter`), 일괄 임포트를 구현합니다.
 */
#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ModelImporter.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/PathRules.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/Asset/RetargetClipBaker.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/AssetSourceLocator.h"
#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Asset/EditorFileTransaction.h"
#include "Editor/Base/Asset/EditorImporterRegistration.h"
#include "Editor/Base/Asset/ModelImport/BodySurfaceTransfer.h"
#include "Editor/Base/Asset/ModelImport/MeshFractureUtil.h"
#include "Editor/Base/Asset/ModelImport/MeshImpostorBaker.h"
#include "Editor/Base/Asset/ModelImport/ModelImportAnimation.h"
#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Asset/ModelImport/ModelImportGeometry.h"
#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Base/Asset/ModelImport/ModelImportVrm.h"
#include "Editor/Base/Asset/ModelImport/ModelMaterialExtract.h"
#include "Editor/Base/Asset/ModelImport/ToonMaterialDef.h"
#include "Editor/Base/Asset/Texture/RawImageData.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/AnimationSet.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Data/Asset/BakeStepList.h"
#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/CookCodeDigest.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Destruction/FractureAsset.h"
#include "Engine/World/Destruction/FractureSettings.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @struct ModelImporterInternal
         * @brief 스킨드 모델과 클립 읽기를 담당합니다. 나머지 도우미는 `ModelImportUtil` · `ModelImportGeometry` · `ModelImportAnimation` · `ModelImportMaterial` · `ModelImportVrm` 에 있습니다.
         */
        struct ModelImporterInternal
        {
            static constexpr float32 kMillimetersPerMeter = 1000.0f;

            /** @brief 모델 임포트의 굽기 단계입니다. 섞는 순서도 이 순서다. */
            using BakeSteps = BakeStepList<MeshFractureUtil, MeshLODLevel, MeshImpostorBaker, BodySurfaceTransfer>;

            /**
             * @brief 규칙의 굽기 단계 글과 판을 원본 해시 @p hash 에 섞습니다. 규칙이 없는 단계는 섞지 않아, 그 단계를 쓰지 않는 모델의 해시는 그대로다.
             * @details 스탬프(`computeSourceHash`)와 단계 호출의 키가 모두 이 결과에서 나온다. 임포트 쪽은 해시 값을 버리고 키만 쓴다(규칙 글만 다시 섞는다).
             *          몸 표면 옮기기의 규칙 글은 몸 메시 id 다(거리는 애니메이션 글에 있다).
             */
            static BakeSteps hashCombineBakeSteps( const ModelImportRule& rule, const uint64 hash )
            {
                const string                             fractureRuleText = rule.makeFractureHashText();
                StringBuilder<constant::buffer::kMax256> fractureTextBuilder;
                if ( fractureRuleText.empty() == false )
                    fractureTextBuilder.appendFormat( "%#;format=%#", fractureRuleText, FractureAsset::kVersion );
                return BakeSteps::mixVersions( hash, fractureTextBuilder.view(), rule.makeLODHashText(), rule.makeImpostorHashText(), rule._bodySurface );
            }

            /**
             * @brief 셋의 리타깃 줄 하나(원본)의 해시와 굽기 키입니다. 줄 글, 펼친 프로필 글, 두 스켈레톤과 원본 클립의 바이트를 섞고 `RetargetClipBaker` 판을 섞는다.
             * @details 프로필은 `_base` 를 펼친 글(`toXML`)을 섞어 부모만 고쳐도 어긋난다. 입력 하나라도 읽지 못하면 빈 값이고, 굽기 쪽도 같은 입력을 읽다 진다.
             */
            static optional<BakeStepList<RetargetClipBaker>> mixRetargetStage( const AnimationSet::Entry& entry )
            {
                RetargetProfile profile; // 굽기(`RetargetClipBaker::bakeClipFile`)와 같이 디스크 사본을 읽는다 — 캐시의 낡은 프로필로 해시를 내지 않는다
                if ( profile.loadCopyFromAsset( AssetID{ entry._retargetProfile } ) == false )
                    return nullopt;
                Hasher hasher;
                hasher.add( profile.toXML(), TextCase::Exact );
                for ( const string* pInput : { &profile.getSourceSkeletonPath(), &profile.getTargetSkeletonPath(), &entry._retargetSourceClip } )
                {
                    vector<uint8> bytes;
                    if ( AssetIO::readBinaryAsset( AssetID{ *pInput }, ByteRange::whole(), bytes ) == false )
                        return nullopt;
                    hasher.add( static_cast<uint64>( bytes.size() ) ); // 길이를 앞에 두어 이웃 파일과 경계가 섞이지 않게 한다
                    hasher.add( bytes.data(), bytes.size() );
                }
                StringBuilder<constant::buffer::kMax512> ruleText;
                ruleText.appendFormat( "profile=%#;source=%#", entry._retargetProfile, entry._retargetSourceClip );
                return BakeStepList<RetargetClipBaker>::mixVersions( hasher.finish(), ruleText.view() );
            }

            /**
             * @brief 구운 클립 옆 스탬프의 글입니다(`<원본 해시> <결과 해시>`). 결과 해시가 있어 구운 클립을 손대도 어긋난다.
             * @return 클립이 있는데 읽지 못하면 없음이다 — 없는 클립(0)과 같은 글을 내면 그 스탬프가 맞는 것으로 읽힌다.
             */
            static optional<string> makeRetargetDigestText( const BakeStepList<RetargetClipBaker>& stage, const DiskPath& clipFile )
            {
                const expected<uint64> clipHash = AssetImportPipeline::computeFileHash( clipFile );
                if ( clipHash.has_value() == false )
                    return nullopt;
                StringBuilder<constant::buffer::kMax64> text;
                text.appendFormat( "%# %#\n", stage.getHash(), *clipHash );
                return text.toString();
            }

            /** @brief 노드 메시의 정점 접근자를 읽지 못했다고 알리고 false 를 돌려줍니다(임포트 실패). */
            static bool reportUnreadableMesh( string_view sourcePath, const cgltf_node& node, const cgltf_data& data )
            {
                SW_LOG_ERROR_ID( "ModelImporter.GlTFMeshNodeVertex", "glTF '%#': the mesh of node '%#' has vertex data that cannot be read", sourcePath, ModelImportUtil::makeNodeName( data, node ).c_str() );
                return false;
            }

            /** @brief 노드의 로컬 변환 행렬(엔진 공간)입니다. */
            static float4x4 readLocalMatrix( const cgltf_node& node )
            {
                float32 arrLocal[ModelImportUtil::kMatrixFloatCount]{};
                cgltf_node_transform_local( &node, arrLocal );
                return ModelImportUtil::convertMatrixToEngineSpace( arrLocal );
            }

            /**
             * @brief 모든 스킨의 관절(노드가 같으면 한 본)로 스켈레톤을 만듭니다. 부모가 앞에 오도록 깊이 우선 순서로 정렬하고, 관절 위의 비관절 조상의
             *        변환은 루트 본에 합칩니다. 역 바인드(메시의 값)는 그 관절을 처음 가진 스킨의 것입니다. 스킨끼리 다르면 경고합니다.
             * @param outMapJointBone 관절 노드에서 본 번호로의 대응입니다.
             * @param outListParentOffset 본마다 부모 본(루트는 장면)과 그 사이 관절이 아닌 노드들의 변환(엔진 공간)입니다. 사이에 노드가 없으면 단위 행렬이며, 클립 샘플에도 같은 행렬을 곱합니다.
             * @param outListBoneInverseBind 본 순서의 역 바인드입니다.
             */
            static bool tryMakeSkeleton( const cgltf_data& data, Skeleton& outSkeleton, unordered_map<const cgltf_node*, int32>& outMapJointBone,
                                         vector<float4x4>& outListParentOffset, vector<float4x4>& outListBoneInverseBind, string_view sourcePath )
            {
                outSkeleton.clear();
                outMapJointBone.clear();
                outListParentOffset.clear();
                outListBoneInverseBind.clear();
                unordered_map<const cgltf_node*, uint32> mapJointSlot;
                vector<const cgltf_node*>                listJoint;
                vector<float4x4>                         listInverseBind;
                for ( cgltf_size skinIndex = 0; skinIndex < data.skins_count; ++skinIndex )
                {
                    const cgltf_skin& skin = data.skins[skinIndex];
                    for ( cgltf_size jointIndex = 0; jointIndex < skin.joints_count; ++jointIndex )
                    {
                        // 역 바인드 행렬이 없는 스킨은 단위 행렬이다(glTF 규약). 적었는데 읽지 못하면 단위 행렬로 두지 않고 실패한다.
                        float4x4 inverseBind = float4x4::Identity;
                        float32  arrMatrix[ModelImportUtil::kMatrixFloatCount]{};
                        if ( skin.inverse_bind_matrices != nullptr )
                        {
                            if ( ModelImportUtil::readFloats( skin.inverse_bind_matrices, jointIndex, arrMatrix, ModelImportUtil::kMatrixFloatCount ) == false )
                            {
                                SW_LOG_ERROR_ID( "ModelImporter.GlTFInverseBindMatrix", "glTF '%#': inverse bind matrix %# of a skin cannot be read", sourcePath, static_cast<uint32>( jointIndex ) );
                                return false;
                            }
                            inverseBind = ModelImportUtil::convertMatrixToEngineSpace( arrMatrix );
                        }
                        const auto it = mapJointSlot.find( skin.joints[jointIndex] );
                        if ( it == mapJointSlot.end() )
                        {
                            mapJointSlot.emplace( skin.joints[jointIndex], static_cast<uint32>( listJoint.size() ) );
                            listJoint.push_back( skin.joints[jointIndex] );
                            listInverseBind.push_back( inverseBind );
                            continue;
                        }
                        // 한 관절을 두 스킨이 다른 바인드로 쓰면 한 팔레트로 둘 다 맞출 수 없으므로 알린다. 대개는 같다.
                        const float4x4& existing  = listInverseBind[it->second];
                        float32         maxDiffer = 0.0f;
                        for ( uint32 element = 0; element < ModelImportUtil::kMatrixFloatCount; ++element )
                        {
                            maxDiffer = MathUtil::max( maxDiffer, MathUtil::abs( existing.data()[element] - inverseBind.data()[element] ) );
                        }
                        if ( maxDiffer > MathUtil::kCoarseEpsilon )
                        {
                            SW_LOG_WARNING_ID( "ModelImporter.GlTFJointDifferentBind", "glTF '%#': joint '%#' has different bind matrices in two skins - the first is used", sourcePath,
                                               ModelImportUtil::makeNodeName( data, *skin.joints[jointIndex] ).c_str() );
                        }
                    }
                }

                // 깊이 우선으로 순회한다. 관절이 아닌 노드도 지나가지만 본은 관절만 만든다. 부모 본은 가장 가까운 관절 조상이다.
                vector<const cgltf_node*> listStack;
                for ( size_t jointIndex = listJoint.size(); jointIndex > 0; --jointIndex )
                {
                    const cgltf_node* pJoint = listJoint[jointIndex - 1];
                    if ( ModelImportAnimation::findJointAncestor( *pJoint, mapJointSlot ) == nullptr )
                        listStack.push_back( pJoint );
                }
                while ( listStack.empty() == false )
                {
                    const cgltf_node* pNode = listStack.back();
                    listStack.pop_back();
                    const auto itSlot = mapJointSlot.find( pNode );
                    if ( itSlot != mapJointSlot.end() && ContainerUtil::contains( outMapJointBone, pNode ) == false )
                    {
                        const cgltf_node* pParentJoint = ModelImportAnimation::findJointAncestor( *pNode, mapJointSlot );
                        const auto        itParent     = pParentJoint != nullptr ? outMapJointBone.find( pParentJoint ) : outMapJointBone.end();
                        if ( pParentJoint != nullptr && itParent == outMapJointBone.end() )
                        {
                            // 깊이 우선이라 부모 관절이 먼저 본이 된다. 없으면 0 번 본으로 조용히 묶지 않고 멈춘다.
                            SW_LOG_ERROR_ID( "ModelImporter.GlTFParentJointMissing", "glTF '%#': the parent joint of '%#' has no bone yet", sourcePath, ModelImportUtil::makeNodeName( data, *pNode ).c_str() );
                            return false;
                        }
                        const int32   parentBone = pParentJoint != nullptr ? itParent->second : int32{ constant::InvalidIndex::kInt32 };
                        BoneTransform local      = ModelImportUtil::convertTransformToEngineSpace( ModelImportAnimation::readNodeLocal( *pNode ) );
                        // 부모 본까지(루트는 장면까지)의 관절 아닌 노드 변환을 합친다 — 관절 사이에 관절 아닌 노드를 둘 수 있다(glTF 명세). 빼면 그 본부터 자리가 어긋난다.
                        float4x4 parentOffset = float4x4::Identity;
                        if ( parentBone < 0 && pNode->parent != nullptr )
                        {
                            float32 arrParentWorld[ModelImportUtil::kMatrixFloatCount]{};
                            cgltf_node_transform_world( pNode->parent, arrParentWorld );
                            parentOffset = ModelImportUtil::convertMatrixToEngineSpace( arrParentWorld );
                        }
                        for ( const cgltf_node* pBetween = pNode->parent; pParentJoint != nullptr && pBetween != nullptr && pBetween != pParentJoint; pBetween = pBetween->parent )
                        {
                            parentOffset = parentOffset * readLocalMatrix( *pBetween );
                        }
                        if ( parentOffset != float4x4::Identity )
                            local = BoneTransform::makeFromMatrix( local.toMatrix() * parentOffset );
                        const expected<int32> boneIndex = outSkeleton.addBone( hashed_string( ModelImportUtil::makeNodeName( data, *pNode ) ), parentBone, local );
                        if ( boneIndex.has_value() == false )
                        {
                            SW_LOG_ERROR_ID( "ModelImporter.GlTFSkinBoneRejected", "glTF '%#': %#", sourcePath, boneIndex.error() );
                            return false;
                        }
                        outListBoneInverseBind.push_back( listInverseBind[itSlot->second] );
                        outMapJointBone.emplace( pNode, *boneIndex );
                        outListParentOffset.push_back( parentOffset );
                    }
                    for ( cgltf_size childIndex = pNode->children_count; childIndex > 0; --childIndex )
                    {
                        if ( pNode->children[childIndex - 1] != nullptr )
                            listStack.push_back( pNode->children[childIndex - 1] );
                    }
                }
                if ( outMapJointBone.size() != listJoint.size() )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFSkinJointsNot", "glTF '%#': skin joints are not one connected hierarchy reachable from their roots", sourcePath );
                    return false;
                }
                if ( listJoint.size() > 0xFFFFu )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFJointsDoNot", "glTF '%#': %# joints do not fit 16-bit bone indices", sourcePath, listJoint.size() );
                    return false;
                }
                return true;
            }

            /**
             * @brief 스킨마다 관절 번호 → 본 번호 표를 @p outListBinding 에 만듭니다.
             * @return 본이 없는 관절이 있으면 오류를 남기고 false 입니다 — 표의 `operator[]` 가 없는 관절을 0 번 본으로 채우던 자리다.
             */
            [[nodiscard]] static bool tryMakeSkinBindings( const cgltf_data& data, const unordered_map<const cgltf_node*, int32>& mapJointBone, string_view sourcePath, vector<ModelImportUtil::SkinBinding>& outListBinding )
            {
                outListBinding.assign( data.skins_count, ModelImportUtil::SkinBinding{} );
                for ( cgltf_size skinIndex = 0; skinIndex < data.skins_count; ++skinIndex )
                {
                    const cgltf_skin&             skin    = data.skins[skinIndex];
                    ModelImportUtil::SkinBinding& binding = outListBinding[skinIndex];
                    binding._pSkin                        = &skin;
                    binding._listJointToBone.resize( skin.joints_count, constant::InvalidIndex::kInt32 );
                    for ( cgltf_size jointIndex = 0; jointIndex < skin.joints_count; ++jointIndex )
                    {
                        const auto itBone = mapJointBone.find( skin.joints[jointIndex] );
                        if ( itBone == mapJointBone.end() )
                        {
                            SW_LOG_ERROR_ID( "ModelImporter.GlTFSkinJointWithoutBone", "glTF '%#': skin %# joint %# has no bone", sourcePath, static_cast<uint32>( skinIndex ), static_cast<uint32>( jointIndex ) );
                            return false;
                        }
                        binding._listJointToBone[jointIndex] = itBone->second;
                    }
                }
                return true;
            }

            /**
             * @brief 관절 아래의 스킨 없는 메시를 부착으로 읽어 결과에 더합니다. 부착은 메시가 노드 로컬 공간에 있고, 변환은 가장 가까운 관절을 기준으로 한다. 사이의 비관절 노드는 곱해서 합친다.
             * @return 메시를 읽지 못하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool readAttachment( const cgltf_data& data, const cgltf_node& node, const cgltf_node& joint, const unordered_map<const cgltf_node*, int32>& mapJointBone,
                                                      unordered_set<string>& inoutUniqueUsedStem, string_view sourcePath, ModelImportResult& inoutResult )
            {
                const auto itJointBone = mapJointBone.find( &joint );
                if ( itJointBone == mapJointBone.end() )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFAttachmentJointMissing", "glTF '%#': attachment '%#' hangs under a joint with no bone", sourcePath, ModelImportUtil::makeNodeName( data, node ).c_str() );
                    return false; // 0 번 본에 조용히 붙이지 않는다
                }
                float32                       arrIdentity[ModelImportUtil::kMatrixFloatCount]{ 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
                ModelImportResult::Attachment attachment{};
                attachment._name       = ModelImportUtil::makeNodeName( data, node );
                attachment._parentBone = inoutResult._skeleton.getBone( static_cast<uint32>( itJointBone->second ) )._name;
                float4x4 local         = float4x4::Identity;
                for ( const cgltf_node* pStep = &node; pStep != nullptr && pStep != &joint; pStep = pStep->parent )
                {
                    local = local * readLocalMatrix( *pStep );
                }
                attachment._localTransform = BoneTransform::makeFromMatrix( local );
                attachment._fileStem       = ModelImportUtil::makeUniqueStem( ModelImportUtil::makeFileStem( attachment._name ), inoutUniqueUsedStem );
                ModelImportUtil::ImportMesh part;
                for ( cgltf_size primitiveIndex = 0; primitiveIndex < node.mesh->primitives_count; ++primitiveIndex )
                {
                    if ( ModelImportGeometry::appendPrimitive( node.mesh->primitives[primitiveIndex], node.mesh, arrIdentity, nullptr, part ) == false )
                        return reportUnreadableMesh( sourcePath, node, data );
                }
                ModelImportGeometry::makeMeshData( part, 0, attachment._mesh );
                if ( attachment._mesh._listVertex.empty() == false )
                    inoutResult._listAttachment.push_back( std::move( attachment ) );
                return true;
            }

            /**
             * @brief 스킨드 모델을 읽습니다. 모든 스킨이 한 스켈레톤을 쓰며, 관절 노드가 같으면 한 본입니다.
             * @param listSectionMaterialName 구간을 나누는 glTF 머티리얼마다의 이름입니다(VRM · 머티리얼이 여럿인 텍스처 glTF). 본 메시를 머티리얼 구간으로도 나눕니다.
             */
            [[nodiscard]] static bool readSkinnedModel( const cgltf_data& data, const vector<const cgltf_node*>& listRoot, const ModelImportRule& rule, const AbsolutePath& sourcePath,
                                                        const vector<string>& listSectionMaterialName, TaskSubsystem* pTaskManager, ModelImportResult& outResult )
            {
                unordered_map<const cgltf_node*, int32> mapJointBone;
                vector<float4x4>                        listParentOffset;
                vector<float4x4>                        listBoneInverseBind;
                if ( tryMakeSkeleton( data, outResult._skeleton, mapJointBone, listParentOffset, listBoneInverseBind, sourcePath.str() ) == false )
                    return false;
                outResult._skeleton.setPartial( rule._bPartialSkeleton == SW_TRUE );
                const uint32 boneCount = outResult._skeleton.getBoneCount();

                vector<ModelImportUtil::SkinBinding> listBinding;
                if ( tryMakeSkinBindings( data, mapJointBone, sourcePath.str(), listBinding ) == false )
                    return false;
                // 스킨 없는 메시를 몸에 합칠 때 쓰는 고정 본 매핑이다. 루트 본 0 에 가중치 1 을 준다.
                ModelImportUtil::SkinBinding rigidBinding{};

                // 노드를 순회하며 메시를 나눈다. 이 스킨을 쓰는 메시는 몸, 관절 아래의 스킨 없는 메시는 부착, 그 밖의 스킨 없는 메시는 몸(루트 본에 가중치 1)이다.
                ModelImportUtil::ImportMesh body;
                const bool                  bSections = listSectionMaterialName.empty() == false;
                // 머티리얼(구간 머티리얼 · 텍스처 PBR 머티리얼 하나)이 색 계수를 가지면 정점에 굽지 않는다 — 두 번 곱한다(정적 모델과 같은 규칙)
                const bool bPBRMaterial  = bSections == false && rule._bImportMaterials == SW_TRUE && ModelImportMaterial::findPBRMaterial( data ) != nullptr;
                body._bBakeMaterialColor = bSections == false && bPBRMaterial == false;
                if ( bPBRMaterial && ModelImportMaterial::readPBRMaterial( data, sourcePath, outResult ) == false )
                    return false;
                vector<const cgltf_node*> listStack( listRoot.rbegin(), listRoot.rend() );
                unordered_set<string>     uniqueUsedStem;
                float32                   arrIdentity[ModelImportUtil::kMatrixFloatCount]{ 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
                while ( listStack.empty() == false )
                {
                    const cgltf_node* pNode = listStack.back();
                    listStack.pop_back();
                    for ( cgltf_size childIndex = pNode->children_count; childIndex > 0; --childIndex )
                    {
                        if ( pNode->children[childIndex - 1] != nullptr )
                            listStack.push_back( pNode->children[childIndex - 1] );
                    }
                    if ( pNode->mesh == nullptr )
                        continue;
                    if ( pNode->skin != nullptr )
                    {
                        // glTF 규약상 스킨드 메시는 노드 변환을 쓰지 않는다. 정점은 바인드 공간에 있다.
                        const ModelImportUtil::SkinBinding& binding = listBinding[static_cast<size_t>( pNode->skin - data.skins )];
                        for ( cgltf_size primitiveIndex = 0; primitiveIndex < pNode->mesh->primitives_count; ++primitiveIndex )
                        {
                            if ( ModelImportGeometry::appendPrimitive( pNode->mesh->primitives[primitiveIndex], pNode->mesh, arrIdentity, &binding, body ) == false )
                                return reportUnreadableMesh( sourcePath.str(), *pNode, data );
                        }
                        continue;
                    }
                    const cgltf_node* pJoint = ModelImportAnimation::findJointAncestor( *pNode, mapJointBone );
                    if ( pJoint == nullptr || rule._bImportAttachments == SW_FALSE )
                    {
                        float32 arrWorld[ModelImportUtil::kMatrixFloatCount]{};
                        cgltf_node_transform_world( pNode, arrWorld );
                        for ( cgltf_size primitiveIndex = 0; primitiveIndex < pNode->mesh->primitives_count; ++primitiveIndex )
                        {
                            if ( ModelImportGeometry::appendPrimitive( pNode->mesh->primitives[primitiveIndex], pNode->mesh, arrWorld, &rigidBinding, body ) == false )
                                return reportUnreadableMesh( sourcePath.str(), *pNode, data );
                        }
                        continue;
                    }
                    if ( readAttachment( data, *pNode, *pJoint, mapJointBone, uniqueUsedStem, sourcePath.str(), outResult ) == false )
                        return false;
                }
                if ( body._listIndex.empty() )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFSkinButNo", "glTF '%#' has a skin but no triangles bound to it", sourcePath.str() );
                    return false;
                }
                if ( bSections )
                {
                    // 본 메시 한 벌에 (머티리얼, 1인칭 가시성) 구간을 둔다. 구간마다 순서를 최적화했으므로 그 순서대로 펼친다.
                    if ( ModelImportMaterial::populateMaterialSections( body, data, listSectionMaterialName, sourcePath.str(), outResult ) == false )
                        return false;
                    if ( outResult._listToonMaterial.empty() == false && ModelImportMaterial::collectSectionTextures( data, sourcePath, outResult ) == false )
                        return false;
                    ModelImportGeometry::makeMeshDataInOrder( body, boneCount, outResult._mesh );
                    outResult._mesh._listSection = ModelImportVrm::makeMeshSections( outResult._listSection );
                }
                else
                {
                    // LOD 는 구간 · 모프 없는 스킨드 메시만 받는다(`Mesh::setLODs`) — 규칙이 맞지 않는 모델에 걸렸으면 LOD 없이 쓰지 않고 임포트를 멈춘다.
                    if ( rule._listLOD.empty() == false && body._listMorphName.empty() == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.GlTFMorphTargetsImport", "glTF '%#' has morph targets - import rule '%#' asks for mesh LODs, which only meshes without morph targets take", sourcePath.str(), rule._name.c_str() );
                        return false;
                    }
                    ModelImportGeometry::makeMeshData( body, boneCount, outResult._mesh );
                    if ( ModelImportGeometry::tryMakeLODLevels( hashCombineBakeSteps( rule, 0 ).makeKey<MeshLODLevel>(), body, rule, sourcePath.str(), boneCount, outResult._mesh._listLOD ) == false )
                        return false;
                }
                if ( rule._listLOD.empty() == false && bSections )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFMaterialSectionsImport", "glTF '%#' has material sections - import rule '%#' asks for mesh LODs, which only meshes without sections take", sourcePath.str(), rule._name.c_str() );
                    return false;
                }
                outResult._mesh._skinBinding._listInverseBind = std::move( listBoneInverseBind );
                outResult._mesh._skinBinding._layoutHash      = outResult._skeleton.getHierarchyHash( boneCount );
                outResult._bSkinned                           = SW_TRUE;
                return readClips( data, mapJointBone, listParentOffset, rule, sourcePath, pTaskManager, outResult );
            }

            /** @brief 클립 하나를 다시 표본하고 압축하는 일의 입력과 결과입니다(`readClips`). */
            struct ClipTask
            {
                const cgltf_animation*  _pAnimation{ nullptr };
                string                  _name;
                ClipTrackContent        _extra{};
                ModelImportResult::Clip _imported{};
                bool                    _bChannelsRead{ false };
                bool                    _bCompressed{ false };
            };

            /** @brief 애니메이션마다 클립 하나를 만들어 규칙의 코덱으로 압축합니다(@p pTaskManager 가 있으면 클립끼리 나눠 돈다 — 결과는 같다). 규칙의 클립 목록에 원본에 없는 이름이 있으면 false 입니다. */
            [[nodiscard]] static bool readClips( const cgltf_data& data, const unordered_map<const cgltf_node*, int32>& mapJointBone, const vector<float4x4>& listParentOffset,
                                                 const ModelImportRule& rule, const AbsolutePath& sourcePath, TaskSubsystem* pTaskManager, ModelImportResult& inoutResult )
            {
                if ( rule._bImportAnimations == SW_FALSE )
                    return true;
                const IAnimationCodec* pCodec = IAnimationCodec::getEntries().findByName( rule._animationCodec );
                if ( pCodec == nullptr )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFUnknownAnimationCodec", "glTF '%#': unknown animation codec '%#'", sourcePath.str(), rule._animationCodec.c_str() );
                    return false;
                }
                unordered_map<string, ClipTrackContent> mapExtra;
                if ( ModelImportAnimation::readClipData( sourcePath, mapExtra ) == false )
                    return false;

                const Skeleton& skeleton       = inoutResult._skeleton;
                int32           rootMotionBone = constant::InvalidIndex::kInt32; // 클립의 루트 모션 트랙 칸 규약(-1 = 루트 모션 없음)
                if ( rule._rootMotionBone.empty() == false )
                {
                    const optional<uint32> foundBone = skeleton.findBoneIndex( hashed_string( rule._rootMotionBone ) );
                    if ( foundBone.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.GlTFRootMotionBone", "glTF '%#': root_motion_bone '%#' is not a joint", sourcePath.str(), rule._rootMotionBone.c_str() );
                        return false;
                    }
                    rootMotionBone = static_cast<int32>( *foundBone );
                }
                // 관절의 레스트 TRS(glTF 공간, 루트에 합치기 전)다. 채널이 없는 성분은 이 값을 쓴다.
                vector<BoneTransform> listRest( skeleton.getBoneCount() );
                for ( const auto& [pNode, boneIndex] : mapJointBone )
                {
                    listRest[static_cast<uint32>( boneIndex )] = ModelImportAnimation::readNodeLocal( *pNode );
                }

                vector<uint8>          listRequestedFound( rule._listClipName.size(), SW_FALSE );
                unordered_set<string>  uniqueUsedStem;
                AnimationCodecSettings animationCodecSettings{};
                animationCodecSettings._precision              = rule._animationPrecision;
                animationCodecSettings._shellDistance          = rule._animationShellDistance;
                animationCodecSettings._keyFrameStripThreshold = rule._animationKeyFrameStripThreshold;
                vector<ClipTask> listTask;
                for ( cgltf_size animationIndex = 0; animationIndex < data.animations_count; ++animationIndex )
                {
                    const cgltf_animation&                   animation = data.animations[animationIndex];
                    StringBuilder<constant::buffer::kMax256> clipNameBuilder;
                    if ( animation.name != nullptr )
                        clipNameBuilder.append( animation.name );
                    else
                        clipNameBuilder.appendFormat( "clip%#", static_cast<uint64>( animationIndex ) );
                    const string clipName = clipNameBuilder.toString();
                    if ( rule._listClipName.empty() == false )
                    {
                        const optional<size_t> requestedIndex = VectorUtil::findIndex( rule._listClipName, clipName );
                        if ( requestedIndex.has_value() == false )
                            continue;
                        listRequestedFound[*requestedIndex] = SW_TRUE;
                    }

                    ClipTask task;
                    task._pAnimation   = &animation;
                    task._name         = clipName;
                    const auto itExtra = mapExtra.find( clipName );
                    if ( itExtra != mapExtra.end() )
                    {
                        task._extra = std::move( itExtra->second );
                        mapExtra.erase( itExtra );
                    }
                    task._imported._fileStem = ModelImportUtil::makeFileStem( clipName );
                    if ( uniqueUsedStem.insert( task._imported._fileStem ).second == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.ClipNameTaken", "glTF '%#': two clips write the same file name '%#' (clip '%#') - rename one of them in the source", sourcePath.str(), task._imported._fileStem.c_str(), clipName.c_str() );
                        return false;
                    }
                    listTask.push_back( std::move( task ) );
                }

                // 클립끼리는 독립이다(원본은 읽기만 하고 클립마다 자기 칸에 쓴다) — 다시 표본 · 압축을 워커와 나눈다. 오류는 아래에서 클립 순서로 남긴다.
                const auto importClip = [&]( uint32, ClipTask& task )
                {
                    task._imported._clip.setName( hashed_string( task._name ) );
                    task._imported._clip.setRootMotionTrack( rootMotionBone );
                    // 모프 가중치 채널은 타깃 이름의 커브가 된다. 가중치만 움직이는 클립(말하기)도 그 길이를 가진다.
                    vector<AnimationClipCurve> listMorphCurve;
                    float32                    morphDuration = 0.0f;
                    AnimationRawClip           rawClip;
                    task._bChannelsRead = ModelImportAnimation::readMorphWeightCurves( *task._pAnimation, rule._animationSampleRate, listMorphCurve, morphDuration ) &&
                                          ModelImportAnimation::resampleAnimation( *task._pAnimation, skeleton, mapJointBone, listRest, listParentOffset, rule._animationSampleRate, Duration::fromSeconds( morphDuration ), rawClip );
                    if ( task._bChannelsRead == false )
                        return;
                    for ( AnimationClipCurve& curve : listMorphCurve )
                    {
                        // 구운 곡선은 키가 원본 키마다 · 표본마다 있다 — 규칙이 허용 오차를 주면 선형 보간으로 되살아나는 키를 뺀다(손으로 적은 곁 데이터의 곡선은 그대로 둔다).
                        if ( rule._animationCurveTolerance > 0.0f )
                            ModelImportAnimation::reduceCurveKeys( curve, rule._animationCurveTolerance );
                        task._imported._clip.addCurve( curve );
                    }
                    applyClipExtra( task._extra, task._imported );
                    task._bCompressed = task._imported._clip.compressFrom( rawClip, *pCodec, animationCodecSettings, &task._imported._stats );
                };
                TaskSubsystem::parallelFor( pTaskManager, span<ClipTask>( listTask ), ParallelSchedule::serialBelow( 2 ), importClip );

                for ( ClipTask& task : listTask )
                {
                    if ( task._bChannelsRead == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.GlTFClipChannelWhose", "glTF '%#': clip '%#' has a channel whose keys cannot be read", sourcePath.str(), task._name.c_str() );
                        return false;
                    }
                    if ( task._bCompressed == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.GlTFClipCouldNot", "glTF '%#': clip '%#' could not be compressed with '%#'", sourcePath.str(), task._name.c_str(), pCodec->getName() );
                        return false;
                    }
                    inoutResult._listClip.push_back( std::move( task._imported ) );
                }
                return validateClipNamesMatched( rule, listRequestedFound, mapExtra, sourcePath.str() );
            }

            /** @brief 클립 부가 데이터(루프 덮어쓰기 · 알림 · 커브)를 가져온 클립에 얹습니다. */
            static void applyClipExtra( const ClipTrackContent& extra, ModelImportResult::Clip& inoutImported )
            {
                if ( extra._loopMode.has_value() )
                    inoutImported._clip.setDefaultLoopMode( *extra._loopMode );
                for ( const AnimationNotifyEvent& event : extra._listNotify )
                {
                    inoutImported._clip.addNotify( event );
                }
                for ( const AnimationClipCurve& curve : extra._listCurve )
                {
                    inoutImported._clip.addCurve( curve );
                }
            }

            /**
             * @brief 규칙이 고른 클립이 원본에 모두 있었는지, 부가 데이터가 가리킨 클립이 모두 가져와졌는지 봅니다. 하나라도 어긋나면 이름을 남기고 false 입니다.
             * @details 부가 데이터에 남은 이름은 원본(또는 규칙이 고른 클립)에 없는 클립입니다. 철자가 틀린 알림이 조용히 사라지지 않도록 오류로 처리합니다.
             */
            [[nodiscard]] static bool validateClipNamesMatched( const ModelImportRule& rule, const vector<uint8>& listRequestedFound,
                                                                const unordered_map<string, ClipTrackContent>& mapLeftoverExtra, string_view sourcePath )
            {
                bool bValid = true;
                for ( size_t requestIndex = 0; requestIndex < rule._listClipName.size(); ++requestIndex )
                {
                    if ( listRequestedFound[requestIndex] == SW_TRUE )
                        continue;
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFImportRuleAsks", "glTF '%#': import rule asks for clip '%#' which the source does not have", sourcePath, rule._listClipName[requestIndex].c_str() );
                    bValid = false;
                }
                for ( const auto& [clipName, extra] : mapLeftoverExtra )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ClipDataNamesClip", "Clip data for '%#' names clip '%#' which is not imported", sourcePath, clipName.c_str() );
                    bValid = false;
                }
                return bValid;
            }

            /** @brief cgltf 가 읽은 데이터의 소유자입니다 — 어느 반환 경로에서도 `cgltf_free` 가 불립니다(반환마다 손으로 풀면 새 경로에서 빠뜨린다). */
            struct GltfData
            {
                cgltf_data* _pData{ nullptr };

                GltfData()                             = default;
                GltfData( const GltfData& )            = delete;
                GltfData& operator=( const GltfData& ) = delete;
                ~GltfData() { cgltf_free( _pData ); }
            };

            /**
             * @brief 파일을 읽어 cgltf 로 파싱 · 버퍼 로드 · 검증합니다. 옳지 않은 부모를 가진 장면 루트는 최상위 조상으로 바꿉니다.
             * @param inoutBytes 파일 바이트입니다. cgltf 는 GLB 의 JSON 청크와 BIN 청크를 이 안에서 가리키므로 @p outData 보다 오래 살아야 한다.
             */
            [[nodiscard]] static bool parseGltf( const AbsolutePath& sourcePath, vector<uint8>& inoutBytes, GltfData& outData )
            {
                if ( AssetSourceLocator::readBytes( sourcePath, inoutBytes ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedReadGlTF", "Failed to read glTF '%#'", sourcePath.str() );
                    return false;
                }
                const uint32 promotedCount = ModelImportGeometry::promoteSceneRootsToTopAncestor( inoutBytes );
                if ( promotedCount > 0 )
                    SW_LOG_WARNING_ID( "ModelImporter.GlTFSceneRootNode", "glTF '%#': %# scene root node(s) have a parent (non-conforming exporter) - using their top-most ancestor instead", sourcePath.str(), promotedCount );

                const string        path   = string( sourcePath.str() );
                const cgltf_options params = ModelImportUtil::makeParams();
                cgltf_result        result = ModelImportGeometry::parseDocument( params, inoutBytes, sourcePath.str(), outData._pData );
                // cgltf 는 버퍼 파일을 스스로 연다 — 원본 뿌리 밖을 가리키는 버퍼는 열기 전에 거른다(이미지는 readImageBytes 가 같은 길로 연다).
                if ( result == cgltf_result_success && ModelImportUtil::areBufferFilesConfined( *outData._pData, sourcePath ) == false )
                    return false;
                if ( result == cgltf_result_success )
                    result = cgltf_load_buffers( &params, outData._pData, path.c_str() );
                if ( result == cgltf_result_success )
                    result = cgltf_validate( outData._pData );
                if ( result != cgltf_result_success )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedReadGlTFCgltf", "Failed to read glTF '%#' (cgltf result %#)", sourcePath.str(), static_cast<uint32>( result ) );
                    return false;
                }
                return true;
            }

            /** @brief 스킨이 있는 모델을 읽습니다. 규칙의 이동 · 재중심이나 LOD 는 스킨드 모델에 맞지 않아 거절합니다. 읽었으면 아바타에 없는 본을 경고합니다. */
            [[nodiscard]] static bool readSkinnedAsset( const cgltf_data& data, const vector<const cgltf_node*>& listRoot, const vector<string>& listSectionMaterialName, const ModelImportRule& rule,
                                                        const AbsolutePath& sourcePath, TaskSubsystem* pTaskManager, ModelImportResult& outResult )
            {
                const bool bMoves = rule._recenter != ModelRecenter::None || rule._arrTranslation[0] != 0.0f || rule._arrTranslation[1] != 0.0f || rule._arrTranslation[2] != 0.0f;
                if ( bMoves )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFSkinnedImportRule", "glTF '%#' is skinned - import rule translation / recenter would break its bind matrices", sourcePath.str() );
                    return false;
                }
                if ( readSkinnedModel( data, listRoot, rule, sourcePath, listSectionMaterialName, pTaskManager, outResult ) == false )
                    return false;
                ModelImportVrm::warnMissingAvatarBones( outResult, sourcePath.str() );
                return true;
            }

            /**
             * @brief 스킨 없는 정적 모델을 읽습니다 — 장면 루트마다 메시를 합치고 규칙을 적용해 머티리얼 구간 또는 LOD 단계를 만든다.
             * @param listSectionMaterialName 구간을 나누는 glTF 머티리얼마다의 이름입니다(VRM · 머티리얼이 여럿인 텍스처 glTF). 비면 구간 없는 메시다.
             */
            [[nodiscard]] static bool readStaticModel( const cgltf_data& data, const vector<const cgltf_node*>& listRoot, const vector<string>& listSectionMaterialName,
                                                       const ModelImportRule& rule, const AbsolutePath& sourcePath, ModelImportResult& outResult )
            {
                const bool                  bSections = listSectionMaterialName.empty() == false;
                ModelImportUtil::ImportMesh merged;
                // 머티리얼(구간 머티리얼 · 텍스처 PBR 머티리얼 하나)이 색 계수를 가지면 정점에 굽지 않는다 — 두 번 곱한다
                merged._bBakeMaterialColor = bSections == false && ( rule._bImportMaterials == SW_FALSE || ModelImportMaterial::findPBRMaterial( data ) == nullptr );
                for ( const cgltf_node* pRoot : listRoot )
                {
                    if ( ModelImportGeometry::appendNode( *pRoot, merged ) == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.GlTFMeshUnderNode", "glTF '%#': a mesh under node '%#' has vertex data that cannot be read", sourcePath.str(), ModelImportUtil::makeNodeName( data, *pRoot ).c_str() );
                        return false;
                    }
                }
                if ( data.animations_count > 0 )
                    SW_LOG_WARNING_ID( "ModelImporter.GlTFAnimationsButNo", "glTF '%#' has %# animations but no skin - node animations are not imported", sourcePath.str(), data.animations_count );

                if ( merged._listIndex.empty() )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFNoTrianglesDefault", "glTF '%#' has no triangles in its default scene (%# primitives skipped)", sourcePath.str(), merged._skippedPrimitiveCount );
                    return false;
                }
                // 일반 glTF 의 PBR 머티리얼(텍스처)은 임포트가 모델 옆 머티리얼로 옮긴다(`ModelImportMaterial::writePBRMaterial`).
                const bool bImportsPBR = bSections == false && rule._bImportMaterials == SW_TRUE;
                if ( bImportsPBR && ModelImportMaterial::readPBRMaterial( data, sourcePath, outResult ) == false ) // 스킨드 모델도 같은 규칙(readSkinnedModel)
                    return false;

                ModelImportGeometry::applyRule( rule, merged );
                // LOD 는 구간 · 모프 없는 메시만 받는다(`Mesh::setLODs`) — 규칙이 맞지 않는 모델에 걸렸으면 LOD 없이 쓰지 않고 임포트를 멈춘다.
                const bool bLODUnsupported = rule._listLOD.empty() == false && ( bSections || merged._listMorphName.empty() == false );
                if ( bLODUnsupported )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFMaterialSectionsMorph", "glTF '%#' has material sections or morph targets - import rule '%#' asks for mesh LODs, which only plain static meshes take", sourcePath.str(),
                                     rule._name.c_str() );
                    return false;
                }
                if ( bSections )
                {
                    if ( ModelImportMaterial::populateMaterialSections( merged, data, listSectionMaterialName, sourcePath.str(), outResult ) == false )
                        return false;
                    if ( outResult._listToonMaterial.empty() == false && ModelImportMaterial::collectSectionTextures( data, sourcePath, outResult ) == false )
                        return false;
                    ModelImportGeometry::makeMeshDataInOrder( merged, 0, outResult._mesh );
                    outResult._mesh._listSection = ModelImportVrm::makeMeshSections( outResult._listSection );
                    return true;
                }
                ModelImportGeometry::makeMeshData( merged, 0, outResult._mesh );
                return ModelImportGeometry::tryMakeLODLevels( hashCombineBakeSteps( rule, 0 ).makeKey<MeshLODLevel>(), merged, rule, sourcePath.str(), 0, outResult._mesh._listLOD );
            }

            /** @brief `.mesh` 옆에 같은 이름으로 쓰는 파일(파쇄 · 충돌)의 자리들입니다. 규칙에 따라 없을 수 있습니다. */
            static vector<AbsolutePath> makeCompanionPaths( const AbsolutePath& meshPath )
            {
                return { FileUtil::toDiskPath( FractureAsset::makePathForMesh( meshPath.str() ) ), FileUtil::toDiskPath( MeshCollisionAsset::makePathForMesh( meshPath.str() ) ) };
            }

            /**
             * @brief 규칙이 `meshCollision` 을 켰으면 `.mesh` 옆에 충돌 기하 `.meshcollision` 을 쓰고, 껐으면 이전 파일을 지웁니다.
             * @return 스킨드 모델에 켰거나 쓰기 · 지우기에 실패하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool writeCollisionAsset( const ModelImportResult& result, const ModelImportRule& rule, string_view sourcePath, const AbsolutePath& outputPath )
            {
                const AbsolutePath collisionPath = FileUtil::toDiskPath( MeshCollisionAsset::makePathForMesh( outputPath.str() ) );
                if ( rule._bMeshCollision == SW_FALSE )
                {
                    if ( FileUtil::exists( collisionPath ) && FileUtil::removeFile( collisionPath ).has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.FailedRemoveStaleCollision", "이전 충돌 에셋 %# 을 지우지 못했다", collisionPath.c_str() );
                        return false;
                    }
                    return true;
                }
                if ( result._bSkinned == SW_TRUE )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.CollisionRuleMatchedSkinned", "규칙 '%#' 의 meshCollision 이 스킨드 모델 %# 에 걸렸다 - 스킨 없는 메시만 충돌 에셋을 만든다", rule._name.c_str(), sourcePath );
                    return false;
                }
                if ( MeshCollisionAsset::makeFromMesh( result._mesh ).saveToFile( collisionPath ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedWriteCollisionAsset", "충돌 에셋 %# 을 쓰지 못했다", collisionPath.c_str() );
                    return false;
                }
                return true;
            }

            /**
             * @brief 파쇄는 규칙에 `fracture` 가 있으면 `.mesh` 옆에 `.fracture` 를 쓰고, 없으면 이전 파일을 지웁니다. 규칙에서 빠진 파쇄가 남지 않게 하기 위해서다.
             * @return 스킨드 모델에 파쇄 규칙이 걸렸거나 쓰기 · 지우기에 실패하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool writeFractureAsset( const ModelImportResult& result, const ModelImportRule& rule, string_view sourcePath, const AbsolutePath& outputPath )
            {
                const AbsolutePath fracturePath = FileUtil::toDiskPath( FractureAsset::makePathForMesh( outputPath.str() ) );
                if ( rule._fracture.has_value() == false )
                {
                    if ( FileUtil::exists( fracturePath ) && FileUtil::removeFile( fracturePath ).has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.FailedRemoveStaleFracture", "Failed to remove stale fracture asset %#", fracturePath.c_str() );
                        return false;
                    }
                    return true;
                }
                if ( result._bSkinned == SW_TRUE )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FractureRuleMatchedSkinned", "Fracture rule '%#' matched skinned model %# - only static meshes fracture", rule._name.c_str(), sourcePath );
                    return false;
                }
                const expected<FractureAsset> fractured = MeshFractureUtil::fracture( hashCombineBakeSteps( rule, 0 ).makeKey<MeshFractureUtil>(), result._mesh._listVertex, result._mesh._listIndex, *rule._fracture );
                if ( fractured.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FractureFailed", "Fracture of %# failed: %#", sourcePath, fractured.error() );
                    return false;
                }
                const FractureAsset& fracture = *fractured;
                if ( fracture.saveToFile( fracturePath ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedWriteFractureAsset", "Failed to write fracture asset %#", fracturePath.c_str() );
                    return false;
                }
                SW_LOG_INFO_ID( "ModelImporter.FracturedPiecesLinksLevels", "Fractured %# -> %# (%# pieces, %# links, %# levels, %# interior triangles)", sourcePath, fracturePath.c_str(), fracture.getPieceCount(),
                                fracture._graph._listLink.size(), fracture._graph.getDepthCount(), fracture.countTriangles( FractureSurfaceSlot::Interior ) );
                return true;
            }

            /**
             * @brief PBR 머티리얼 하나를 임포스터 굽기의 표면으로 옮깁니다(알베도 이미지를 풀고 기본 색 · 마스크 컷오프를 싣는다). 텍스처가 없으면 기본 색 × 정점 색이다.
             * @return 알베도 이미지를 풀지 못하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool tryMakeImpostorSurface( const ModelImportPBRMaterial& pbr, string_view sourcePath, MeshImpostorBaker::Surface& outSurface )
            {
                outSurface                       = MeshImpostorBaker::Surface{};
                outSurface._baseColor            = pbr._baseColor;
                outSurface._alphaCutoff          = pbr._bAlphaCutoff == SW_TRUE ? pbr._alphaCutoff : 0.0f;
                const ModelImportTexture& albedo = pbr._arrTexture[PBRTextureSlot::Albedo];
                if ( albedo._bytes.empty() )
                    return true;
                RawImageData image;
                if ( RawImageData::loadImageFromMemory( albedo._bytes.data(), albedo._bytes.size(), image ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ImpostorAlbedoUnreadable", "glTF '%#': albedo image '%#' of material '%#' cannot be decoded for the impostor bake", sourcePath,
                                     albedo._fileStem.c_str(), pbr._name.c_str() );
                    return false;
                }
                outSurface._listTexel = std::move( image._bytes );
                outSurface._width     = static_cast<uint32>( image._width );
                outSurface._height    = static_cast<uint32>( image._height );
                return true;
            }

            /**
             * @brief 규칙에 `impostor` 가 있으면 메시의 팔면체 임포스터를 굽고 서술을 메시 데이터에 싣습니다(`.mesh` 의 `IMPO`). 아틀라스는 `writeImpostorAtlas` 가 옆 폴더에 쓴다.
             * @details 표면은 구간마다 그 구간의 glTF PBR 머티리얼이고(`ModelImportResult::_listPBRMaterial`), 구간이 없으면 모델 머티리얼(`_pbrMaterial`)이다. 머티리얼 색을 정점에 구운
             *          모델은 기본 색 흰색 × 정점 색이다. 툰(VRM) 구간 · 스킨드 모델은 임포스터를 받지 않는다(식생의 정적 메시만).
             */
            [[nodiscard]] static bool bakeImpostor( const ModelImportRule& rule, string_view sourcePath, ModelImportResult& inoutResult, MeshImpostorBaker& outBaker )
            {
                outBaker = MeshImpostorBaker{};
                if ( rule._impostor.has_value() == false )
                    return true;
                if ( inoutResult._bSkinned == SW_TRUE || inoutResult._listToonMaterial.empty() == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ImpostorRuleMatchedSkinned", "Impostor rule '%#' matched %# - only static non-VRM meshes bake an impostor", rule._name.c_str(), sourcePath );
                    return false;
                }
                vector<MeshImpostorBaker::Surface> listSurface;
                if ( inoutResult._listSection.empty() )
                {
                    listSurface.emplace_back();
                    if ( inoutResult._pbrMaterial._bPresent == SW_TRUE && tryMakeImpostorSurface( inoutResult._pbrMaterial, sourcePath, listSurface.back() ) == false )
                        return false;
                }
                for ( const ModelImportSection& section : inoutResult._listSection )
                {
                    listSurface.emplace_back();
                    const bool bHasMaterial = section._materialIndex < inoutResult._listPBRMaterial.size();
                    if ( bHasMaterial && tryMakeImpostorSurface( inoutResult._listPBRMaterial[section._materialIndex], sourcePath, listSurface.back() ) == false )
                        return false;
                }
                const ModelImportImpostorRule& impostorRule = *rule._impostor;
                if ( outBaker.bake( hashCombineBakeSteps( rule, 0 ).makeKey<MeshImpostorBaker>(), inoutResult._mesh, listSurface, impostorRule._framesPerAxis, impostorRule._frameResolution, inoutResult._mesh._impostor ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ImpostorBakeFailed", "Impostor bake of %# failed (rule '%#') - see the bake error above", sourcePath, rule._name.c_str() );
                    return false;
                }
                return true;
            }

            /**
             * @brief 구운 임포스터 아틀라스를 메시 옆 폴더에 DDS 두 장으로 씁니다(`MeshImpostor::makeAlbedoPath`). 임포스터가 없으면 아무것도 하지 않는다(옆 폴더는 임포트마다 비운다).
             * @details 쿠킹 묶음마다 같은 밉(`MeshImpostorBaker::makeAtlasMipChain`)으로 변형(`a.astc.dds` …)도 굽는다. 옷차림 아틀라스처럼 원본 파일이 없어 `--cook-texture-variants` 가 다시 만들 수 없다.
             *          두 장 모두 색 용도다. 노멀 · 깊이는 rgb 노멀 + a 깊이라 2 채널 노멀 형식(ETC2 묶음의 EAC_RG11)에 담기지 않는다.
             */
            [[nodiscard]] static bool writeImpostorAtlas( const MeshImpostor& impostor, const MeshImpostorBaker& baker, const AbsolutePath& sourcePath, const AbsolutePath& outputPath )
            {
                if ( impostor._framesPerAxis == 0u )
                    return true;
                const AbsolutePath albedoPath = FileUtil::toDiskPath( MeshImpostor::makeAlbedoPath( outputPath.str() ) );
                const AbsolutePath normalPath = FileUtil::toDiskPath( MeshImpostor::makeNormalDepthPath( outputPath.str() ) );
                if ( FileUtil::ensureParentFolderExists( albedoPath ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedWriteImpostor", "Failed to write impostor atlas %#", albedoPath.c_str() );
                    return false;
                }
                // 엔진 설정은 프로세스 전역 칸이라 워커에서 읽는다. 없으면 멈춘다 — BC 본만 두면 Android 가 말없이 비압축 RGBA8 을 읽는다.
                vector<TextureFormatFamily> listCookFamily;
                if ( TextureFormatFamily::tryResolveEngineCookFamilies( listCookFamily ) == false )
                    return false;
                for ( const bool bAlbedo : { true, false } )
                {
                    const vector<vector<uint8>> listMipBytes = baker.makeAtlasMipChain( impostor, bAlbedo );
                    vector<const uint8*>        listMip;
                    vector<uint8>               payload;
                    for ( const vector<uint8>& level : listMipBytes )
                    {
                        listMip.push_back( level.data() );
                        payload.insert( payload.end(), level.begin(), level.end() );
                    }
                    const AbsolutePath& basePath   = bAlbedo ? albedoPath : normalPath;
                    const uint32        dxgiFormat = bAlbedo ? DDSFormat::kDXGIFormatR8G8B8A8UnormSRGB : DDSFormat::kDXGIFormatR8G8B8A8Unorm;
                    if ( listMip.empty() || ImageFileWriter::writeDDS( basePath, payload, baker._size, baker._size, static_cast<uint32>( listMip.size() ), dxgiFormat ) == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.FailedWriteImpostor", "Failed to write impostor atlas %#", basePath.c_str() );
                        return false;
                    }
                    for ( const TextureFormatFamily& family : listCookFamily )
                    {
                        const AbsolutePath variantPath = FileUtil::toDiskPath( TextureFormatFamily::makeVariantPath( basePath.str(), family._suffix ) );
                        if ( TextureImporter::writeVariantMipChain( listMip, baker._size, baker._size, family, TextureFormatUsage::Color, bAlbedo, sourcePath, variantPath ) == false )
                        {
                            SW_LOG_ERROR_ID( "ModelImporter.FailedWriteImpostorVariant", "Failed to write impostor atlas variant %#", variantPath.c_str() );
                            return false;
                        }
                    }
                }
                SW_LOG_INFO_ID( "ModelImporter.ImpostorBaked", "Baked impostor %# (%# x %# frames of %# px, radius %#)", albedoPath.c_str(), impostor._framesPerAxis, impostor._framesPerAxis,
                                impostor._frameResolution, impostor._radius );
                return true;
            }

            /**
             * @brief 읽은 모델 @p result 의 산출물(`.mesh` · 임포스터 아틀라스 · 머티리얼 · 파쇄 · 충돌 · 스켈레톤 · 부착 메시 · 클립 · 프리팹)을 씁니다. 하나라도 지면 오류를 남기고 false 입니다(앞 판 되돌리기는 `importModel`).
             * @details 임포스터는 부르는 쪽이 미리 굽는다(@p impostorBaker). 서술이 `.mesh` 에 든다.
             */
            [[nodiscard]] static bool writeImportedFiles( const AssetPaths& assetPaths, const AbsolutePath& sourcePath, const ModelImportRule& rule, const AbsolutePath& outputPath, ModelImportResult& result,
                                                          const MeshImpostorBaker& impostorBaker )
            {
                const AbsolutePath sideFolder = ModelImporter::makeImportedSideFolder( outputPath );
                if ( MeshAssetFormat::saveToFile( outputPath, result._mesh ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedWriteMeshAsset", "Failed to write mesh asset %#", outputPath.str() );
                    return false;
                }
                if ( writeImpostorAtlas( result._mesh._impostor, impostorBaker, sourcePath, outputPath ) == false )
                    return false;
                if ( ModelImportMaterial::writeMaterialSections( result, sourcePath, sideFolder ) == false )
                    return false;
                if ( ModelImportMaterial::writePBRMaterial( result, sourcePath, sideFolder ) == false )
                    return false;
                if ( writeFractureAsset( result, rule, sourcePath.str(), outputPath ) == false )
                    return false;
                if ( writeCollisionAsset( result, rule, sourcePath.str(), outputPath ) == false )
                    return false;
                const string stem{ PathUtil::removeExtension( PathUtil::getFileNamePart( outputPath.str() ) ) };
                if ( result._bSkinned == SW_FALSE )
                {
                    if ( ModelImportVrm::writeSectionPrefab( assetPaths, result, outputPath, sideFolder, stem ) == false )
                        return false;
                    SW_LOG_INFO_ID( "ModelImporter.ImportedModelTriangles", "Imported model: %# -> %# (%# triangles)", sourcePath.str(), outputPath.str(), result._mesh._listIndex.size() / 3 );
                    return true;
                }

                if ( writeAttachments( assetPaths, sideFolder, result ) == false )
                    return false;
                const AbsolutePath skeletonPath = ModelImporter::makeImportedSkeletonPath( sideFolder, stem );
                if ( ReflectedXMLFile::saveDesc( skeletonPath, result._skeleton ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedWriteSkeleton", "Failed to write skeleton %#", skeletonPath.c_str() );
                    return false;
                }
                if ( ModelImportVrm::writeVrmAvatar( result, sourcePath.str(), sideFolder, stem ) == false )
                    return false;
                if ( ModelImportVrm::writeSectionPrefab( assetPaths, result, outputPath, sideFolder, stem ) == false )
                    return false;
                uint64 rawByteTotal        = 0;
                uint64 compressedByteTotal = 0;
                if ( writeClips( assetPaths, result, rule, sideFolder, stem, rawByteTotal, compressedByteTotal ) == false )
                    return false;
                SW_LOG_INFO_ID( "ModelImporter.ImportedSkinnedModelTriangles", "Imported skinned model: %# -> %# (%# triangles, %# bones, %# attachments, %# clips, clips %# -> %# bytes)", sourcePath.str(),
                                outputPath.str(), result._mesh._listIndex.size() / 3, result._skeleton.getBoneCount(), result._listAttachment.size(), result._listClip.size(), rawByteTotal,
                                compressedByteTotal );
                return true;
            }

            /** @brief 옆 폴더가 아니라 제 형식 폴더(`ModelImporter::makeImportedFormatFolder`)에 쓰는 결과의 접미사들입니다. */
            static vector<string_view> collectFormatSuffixes()
            {
                vector<string_view> listSuffix;
                for ( const AssetImportedFolder& imported : ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules()._listImportedFolder )
                {
                    if ( imported._folder != ModelImporter::kImportFolder )
                        continue;
                    for ( const AssetFormatFolder& format : imported._listFormatFolder )
                    {
                        listSuffix.push_back( format._suffix );
                    }
                }
                return listSuffix;
            }

            /**
             * @brief @p importedMeshPath 의 옆 폴더 아래에 결과를 두는 다른 원본들의 자리를 @p outUniqueStemKey 에 모읍니다(원본 트리의 같은 자리 `Content/<x>/raw/models/<y>/` 의 모델 파일).
             * @return 원본 폴더를 끝까지 훑지 못하면 false 입니다. 모자란 목록이면 상위 모델 임포트가 하위 모델의 결과를 제 옆 파일로 알고 치운다.
             */
            [[nodiscard]] static bool collectNestedStems( const AbsolutePath& importedMeshPath, unordered_set<string>& outUniqueStemKey )
            {
                outUniqueStemKey.clear();
                const optional<AbsolutePath> contentRoot = EditorPaths::findContentRootOf( importedMeshPath );
                if ( contentRoot.has_value() == false )
                    return true; // 뿌리 밖 결과(테스트 임시 폴더)는 다른 원본의 자취가 없다
                const string       contentID = AssetPaths::toContentAssetID( *contentRoot, importedMeshPath.removeExtension().str() );
                const AbsolutePath rawPath   = contentID.empty() ? AbsolutePath{} : AssetPaths::joinContentPath( *contentRoot, AssetIdentityRules::makeImportSourceID( contentID ) );
                if ( rawPath.empty() || FileUtil::isFolder( rawPath ) == false )
                    return true;
                vector<AbsolutePath> listSource;
                if ( EditorContentScan::collectFiles( rawPath, "", listSource, ScanDepth::Recursive ) == false )
                    return false; // 훑기가 이유를 남겼다
                const vector<string_view> listFormatSuffix = collectFormatSuffixes();
                for ( const AbsolutePath& source : listSource )
                {
                    if ( ModelImportUtil::isSourceModel( source.str() ) == false )
                        continue;
                    const AbsolutePath nestedMesh = ModelImporter::makeImportedModelPath( *contentRoot, source );
                    outUniqueStemKey.insert( EditorFileTransaction::makeStemKey( nestedMesh.str() ) );
                    for ( const string_view suffix : listFormatSuffix )
                    {
                        const AbsolutePath nestedFolder = ModelImporter::makeImportedFormatFolder( ModelImporter::makeImportedSideFolder( nestedMesh ), suffix );
                        outUniqueStemKey.insert( PathUtil::normalizePath( nestedFolder.str() ).str() ); // 폴더라 확장자를 떼지 않는다
                    }
                }
                return true;
            }

            /** @brief 결과 파일 @p path 가 @p uniqueStemKey 가운데 한 원본의 것(`.mesh` · `.fracture` · `.meshcollision` · 옆 폴더 안)인지 봅니다. */
            static bool matchesStem( const string& path, const unordered_set<string>& uniqueStemKey )
            {
                const optional<FileEntryType> hit = EditorFileTransaction::findStemMatch( path, uniqueStemKey );
                if ( hit == FileEntryType::File )
                    return MeshAssetFormat::isMeshAssetPath( path ) || StringUtil::endsWith( path, FractureAsset::kExtension ) || StringUtil::endsWith( path, MeshCollisionAsset::kExtension );
                return hit == FileEntryType::Folder;
            }

            /** @brief 부착 메시를 옆 폴더에 쓰고 @p inoutResult 의 스켈레톤에 부착 표를 싣습니다. 쓰기에 실패하면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool writeAttachments( const AssetPaths& assetPaths, const AbsolutePath& sideFolder, ModelImportResult& inoutResult )
            {
                for ( const ModelImportResult::Attachment& attachment : inoutResult._listAttachment )
                {
                    const AbsolutePath partPath = ModelImportUtil::makeSidePath( sideFolder.join( ModelImportUtil::kPartFolder ), attachment._fileStem, MeshAssetFormat::kExtension );
                    if ( MeshAssetFormat::saveToFile( partPath, attachment._mesh ) == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.FailedWriteAttachmentMesh", "Failed to write attachment mesh %#", partPath.c_str() );
                        return false;
                    }
                    SkeletonAttachment entry{};
                    entry._name           = attachment._name;
                    entry._meshPath       = ModelImporter::recordOutputIdentity( assetPaths, partPath );
                    entry._parentBone     = attachment._parentBone;
                    entry._localTransform = attachment._localTransform;
                    if ( inoutResult._skeleton.addAttachment( entry, partPath.str() ) == false )
                        return false; // 스켈레톤이 까닭을 남겼다
                }
                return true;
            }

            /**
             * @brief 클립마다 `<x>/animation/<모델>/<클립 이름>.animclip` 을 쓰고 이름 → 파일 표(`<옆 폴더>/<y>.animset.xml`)를 쓰며 원본 · 압축 바이트 합을 더합니다.
             * @return 쓰기에 실패하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool writeClips( const AssetPaths& assetPaths, const ModelImportResult& result, const ModelImportRule& rule, const AbsolutePath& sideFolder, string_view stem,
                                                  uint64& inoutRawByteTotal, uint64& inoutCompressedByteTotal )
            {
                if ( result._listClip.empty() )
                    return true;
                const AbsolutePath clipFolder = ModelImporter::makeImportedFormatFolder( sideFolder, AnimationClip::kExtension );
                AnimationSet       animationSet;
                for ( const ModelImportResult::Clip& imported : result._listClip )
                {
                    vector<uint8> bytes;
                    imported._clip.makeBytes( bytes );
                    const AbsolutePath clipPath = ModelImportUtil::makeSidePath( clipFolder, imported._fileStem, AnimationClip::kExtension );
                    if ( FileUtil::writeFile( clipPath, bytes ).has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.FailedWriteAnimationClip", "Failed to write animation clip %#", clipPath.c_str() );
                        return false;
                    }
                    animationSet.setClip( imported._fileStem, ModelImporter::recordOutputIdentity( assetPaths, clipPath ) );
                    const AnimationCodecStats& stats = imported._stats;
                    inoutRawByteTotal += stats._rawByteCount;
                    inoutCompressedByteTotal += stats._compressedByteCount;
                    const float32 ratio = stats._compressedByteCount > 0 ? static_cast<float32>( stats._rawByteCount ) / static_cast<float32>( stats._compressedByteCount ) : 0.0f;
                    SW_LOG_INFO_ID( "ModelImporter.ClipBytesXMax", "Clip '%#' (%#): %# s, %# -> %# bytes (x%#), max error %# mm", imported._clip.getName().c_str(), rule._animationCodec.c_str(),
                                    imported._clip.getDuration().toSeconds(), stats._rawByteCount, stats._compressedByteCount, ratio, stats._maxError * kMillimetersPerMeter );
                }
                const AbsolutePath setPath = ModelImportUtil::makeSidePath( sideFolder, stem, AnimationSet::kExtension );
                if ( FileUtil::writeFile( setPath, animationSet.saveToString() ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.FailedWriteAnimationSet", "Failed to write animation set %#", setPath.c_str() );
                    return false;
                }
                return true;
            }

            /** @brief 임포트 결과 @p importedMeshPath 의 모델이 꺼낸 이미지를 두는 원본 텍스처 폴더(`Content/<x>/raw/textures/<y>`)입니다. 콘텐츠 뿌리 밖이면 빈 경로입니다. */
            static AbsolutePath findImageFolder( const AbsolutePath& importedMeshPath )
            {
                const optional<AbsolutePath> contentRoot = EditorPaths::findContentRootOf( importedMeshPath );
                const string                 meshID      = contentRoot.has_value() ? AssetPaths::toContentAssetID( *contentRoot, importedMeshPath.str() ) : string{};
                const string                 sourceID    = meshID.empty() ? string{} : AssetIdentityRules::makeImportSourceID( meshID );
                return sourceID.empty() ? AbsolutePath{} : ModelImportMaterial::makeRawTextureFolder( AssetIdentityRules::makeSourceDiskPath( *contentRoot, sourceID ) );
            }

            /**
             * @brief 모델이 꺼낸 이미지 원본 가운데 있는 것을 @p outListPath 끝에 더합니다. 같은 폴더의 손 텍스처는 뺍니다(`AssetImportPipeline::isExtractedSource`).
             * @return 폴더를 끝까지 훑지 못하면 false 입니다.
             */
            [[nodiscard]] static bool collectExtractedImages( const AbsolutePath& importedMeshPath, vector<AbsolutePath>& outListPath )
            {
                const AbsolutePath imageFolder = findImageFolder( importedMeshPath );
                if ( imageFolder.empty() || FileUtil::isFolder( imageFolder ) == false )
                    return true;
                vector<AbsolutePath> listFile;
                if ( EditorContentScan::collectFiles( imageFolder, "", listFile, ScanDepth::TopOnly ) == false )
                    return false; // 훑기가 이유를 남겼다
                for ( AbsolutePath& file : listFile )
                {
                    if ( AssetMeta::isSidecarPath( file.str() ) == false && AssetImportPipeline::isExtractedSource( file ) )
                        outListPath.push_back( std::move( file ) );
                }
                return true;
            }

            /**
             * @brief 머티리얼 글 @p text 의 텍스처(`"….dds"`) 가운데 이 모델의 이미지 폴더 @p imageFolder 에 원본을 두는 것이 모두 서 있으면 true 입니다.
             * @details 꺼낸 이미지는 파일과 쓰임을 선언한 서술이 함께 있어야 한다 — DDC 는 이미지 바이트만 되살린다. 손 텍스처는 서술만 있어도 된다(저장소 밖 원본).
             */
            static bool hasImageSources( const AbsolutePath& contentRoot, const AbsolutePath& imageFolder, string_view text )
            {
                const AssetIdentityRules&               rules     = ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules();
                const string                            folderKey = PathUtil::normalizePath( imageFolder.str() ).str();
                StringBuilder<constant::buffer::kMax32> endingBuilder;
                endingBuilder.appendFormat( "%#\"", TextureImporter::kImportedExtension );
                const string_view                          ending = endingBuilder.view();
                vector<AssetIdentityRules::ImportedSource> listSource;
                for ( size_t at = text.find( ending ); at != string_view::npos; at = text.find( ending, at + ending.size() ) )
                {
                    const size_t begin = text.rfind( '"', at );
                    if ( begin == string_view::npos )
                        continue;
                    listSource.clear();
                    rules.collectImportedSources( text.substr( begin + 1, at + ending.size() - 1 - ( begin + 1 ) ), listSource );
                    bool bInFolder = false;
                    bool bFound    = false;
                    for ( const AssetIdentityRules::ImportedSource& source : listSource )
                    {
                        const AbsolutePath sourcePath = AssetIdentityRules::makeSourceDiskPath( contentRoot, source._sourceID );
                        if ( PathUtil::normalizePath( sourcePath.getParent().str() ).str() != folderKey )
                            continue;
                        bInFolder = true;
                        bFound    = bFound || ( FileUtil::isRegularFile( AssetMeta::makePath( sourcePath ) ) && ( FileUtil::isRegularFile( sourcePath ) || AssetImportPipeline::isExtractedSource( sourcePath ) == false ) );
                    }
                    if ( bInFolder && bFound == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 규칙의 몸 메시(`body_surface`)에서 스킨 · 체형 모프를 장비 메시 @p inoutMesh 로 옮깁니다(`BodySurfaceTransfer::transfer`).
             * @param key 모델 임포트의 굽기 단계 목록이 만든 키입니다(판 `BodySurfaceTransfer::kBakeVersion` 을 원본 해시에 섞는 목록).
             * @return 몸 메시를 읽지 못했거나 몸 표면에서 `body_surface_distance` 보다 먼 정점이 있으면 오류를 남기고 false 입니다(메시는 그대로).
             */
            static bool transferBodySurface( const BakeStepKey<BodySurfaceTransfer>& key, string_view sourcePath, const ModelImportRule& rule, MeshAssetData& inoutMesh )
            {
                // 디스크에서 바로 읽는다 — 공유 캐시(`MeshCache`)는 열린 에디터가 쥔 옛 몸일 수 있어, 새 몸의 내용으로 적은 원본 해시와 다른 몸의 가중치가 결과에 남았다.
                MeshAssetData    bodyData{};
                shared_ptr<Mesh> body      = Mesh::create( MeshCPUAccess::Keep );
                const bool       bBodyRead = MeshAssetFormat::loadFromAsset( AssetID{ rule._bodySurface }, bodyData ) && body->setGeometryWithTangents( std::move( bodyData._listVertex ), std::move( bodyData._listIndex ) );
                if ( bBodyRead == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ImportRuleBodyMesh", "Import rule '%#': body mesh '%#' for the surface transfer of %# cannot be read", rule._name.c_str(), rule._bodySurface.c_str(), sourcePath );
                    return false;
                }
                // 몸이 스킨이 아니면 옮길 가중치가 없다 — 진행하면 옷의 스킨 정점에 빈 바인드가 붙는다. 몸 규칙이 틀린 것이라 멈춘다.
                if ( bodyData._skinBinding.getBoneCount() == 0 )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ImportRuleBodyNotSkinned", "Import rule '%#': body mesh '%#' for the surface transfer of %# has no skin - the garment would get no weights", rule._name.c_str(),
                                     rule._bodySurface.c_str(), sourcePath );
                    return false;
                }
                if ( body->setSkin( std::move( bodyData._listSkinVertex ), std::move( bodyData._skinBinding ) ) == false || body->setMorphTargets( std::move( bodyData._listMorphTarget ) ) == false )
                    return false; // 메시가 까닭을 남겼다
                shared_ptr<Mesh> garment = Mesh::create( MeshCPUAccess::Keep );
                if ( garment->setGeometryWithTangents( vector<MeshVertex>( inoutMesh._listVertex ), vector<uint32>( inoutMesh._listIndex ) ) == false )
                    return false; // 메시가 까닭을 남겼다(임포트가 만든 번호라 생기지 않아야 한다)
                // 옷의 뼈 번호가 몸 본 수 밖이면 setSkin 이 거절한다(옷 규칙이 몸과 다른 스켈레톤을 쓴 것이다).
                if ( garment->setSkin( inoutMesh._listSkinVertex, body->getSkinBinding() ) == false || garment->setMorphTargets( inoutMesh._listMorphTarget ) == false )
                    return false;
                const uint32 unboundCount = BodySurfaceTransfer::transfer( key, *body, *garment, rule._bodySurfaceDistance );
                if ( unboundCount > 0 )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.ImportRuleVerticesFarther", "Import rule '%#': %# of %# vertices of %# are farther than %# m from body '%#' - move the garment onto the body or raise body_surface_distance",
                                     rule._name.c_str(), unboundCount, garment->getVertexCount(), sourcePath, rule._bodySurfaceDistance, rule._bodySurface.c_str() );
                    return false;
                }
                inoutMesh._listSkinVertex  = garment->getSkinVertices();
                inoutMesh._skinBinding     = garment->getSkinBinding(); // 가중치의 번호가 몸의 본이므로 바인드도 몸의 것이다
                inoutMesh._listMorphTarget = garment->getMorphTargets();
                SW_LOG_INFO_ID( "ModelImporter.TransferredSkinMorphTargets", "Transferred skin and %# morph targets of '%#' onto %#", static_cast<uint32>( inoutMesh._listMorphTarget.size() ), rule._bodySurface.c_str(), sourcePath );
                return true;
            }

            /**
             * @brief 손으로 쓴 애니메이션 셋의 리타깃 줄(`<clip … retarget="…"/>`)이 가리키는 원본 클립을 프로필로 구워 `AnimationSet::makeRetargetedClipPath` 에 둡니다. 검사 모드는 빠진 것만 보고합니다.
             * @details 구운 클립은 모델 가져오기 산출물(`models/`)이다 — 언리얼 리타깃 배치가 만든 애니메이션 시퀀스와 같은 자리. 원본은 위에서 가져온 클립이다. 원본 클립 둘이 같은 자리에 구우면 문제로 낸다.
             */
            static void bakeRetargetedClips( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, WriteMode mode, AssetImportSummary& inoutSummary )
            {
                // 손으로 쓴 셋의 `<clip … retarget="…"/>` 줄이 대상이다. 임포트 산출물 셋도 훑지만 리타깃 줄이 없어 건너뛴다(폴더 이름으로 거르지 않는다).
                // 굽기는 클립 몇 개라 가볍다 — 가져올 때마다 다시 구워 원본 · 프로필이 바뀐 것을 놓치지 않는다.
                vector<AbsolutePath> listSetFile;
                if ( AssetPaths::collectContentFiles( contentRoot, AnimationSet::kExtension, listSetFile ) == false )
                {
                    inoutSummary._listProblem.push_back( "retarget bake: the animation sets under the content root could not be listed" );
                    return;
                }
                unordered_map<string, string> mapClipInput; // 구운 클립 자리 → 그 입력(프로필 · 원본 클립)
                for ( const AbsolutePath& setFile : listSetFile )
                {
                    AnimationSet set;
                    if ( set.loadCopyFromAsset( AssetID{ assetPaths.toAssetID( setFile ) } ) == false )
                        continue; // 셋 읽기가 이유를 남겼다 — 셋을 쓰는 쪽이 같은 오류로 멈춘다
                    for ( const AnimationSet::Entry& entry : set.getEntries() )
                    {
                        if ( entry._retargetProfile.empty() )
                            continue;
                        // 구운 클립은 프로필 폴더 아래 원본 클립의 파일 이름이다. 이름이 같은 다른 원본이면 뒤의 것이 앞의 것을 덮으므로 굽지 않고 알린다.
                        StringBuilder<constant::buffer::kMax512> inputBuilder;
                        inputBuilder.appendFormat( "%#|%#", entry._retargetProfile, entry._retargetSourceClip );
                        const auto owner = mapClipInput.emplace( string( entry._clipPath ), inputBuilder.toString() );
                        if ( owner.second == false && string_view{ owner.first->second } != inputBuilder.view() )
                        {
                            StringBuilder<constant::buffer::kMax512> problemBuilder;
                            problemBuilder.appendFormat( "retarget bake: '%#' is written by two source clips (%# and %#) - rename one of the clips in its model", entry._clipPath, owner.first->second, inputBuilder.view() );
                            inoutSummary._listProblem.push_back( problemBuilder.toString() );
                            continue;
                        }
                        const optional<DiskPath> outFile = assetPaths.toDiskPath( entry._clipPath );
                        if ( outFile.has_value() == false )
                        {
                            StringBuilder<constant::buffer::kMax512> problemBuilder;
                            problemBuilder.appendFormat( "retarget bake: '%#' has no disk place", entry._clipPath );
                            inoutSummary._listProblem.push_back( problemBuilder.toString() );
                            continue;
                        }
                        const optional<BakeStepList<RetargetClipBaker>> stage      = ModelImporterInternal::mixRetargetStage( entry );
                        const DiskPath                                  digestFile = outFile->appendSuffix( ".stamp" );
                        if ( mode == WriteMode::CheckOnly )
                        {
                            // 결과가 있는지만 보면 옛 판 · 옛 원본으로 구운 클립도 지난다. 모델 스탬프와 같이 원본 · 판 · 결과 해시를 대조한다.
                            string                 digestText;
                            const optional<string> currentText = stage.has_value() ? ModelImporterInternal::makeRetargetDigestText( *stage, *outFile ) : nullopt;
                            const bool             bFresh      = currentText.has_value() && FileUtil::readOptionalTextFile( digestFile, digestText ) == ReadResult::Read && digestText == *currentText;
                            if ( bFresh == false )
                            {
                                StringBuilder<constant::buffer::kMax512> problemBuilder;
                                problemBuilder.appendFormat( "retarget bake: '%#' is missing or stale (source, profile, skeleton or bake version changed) - run App --import-models", entry._clipPath );
                                inoutSummary._listProblem.push_back( problemBuilder.toString() );
                            }
                            continue;
                        }
                        AssetWriter            writer{ AssetWriteBaseline::None };
                        const bool             bBaked    = stage.has_value() && writer.save( *outFile, [&entry, &stage]( const AbsolutePath& writable )
                        { return RetargetClipBaker::bakeClipFile( stage->makeKey<RetargetClipBaker>(), AssetID{ entry._retargetProfile },
                                                                  AssetID{ entry._retargetSourceClip }, writable.str() ); } ) == AssetWriteResult::Written;
                        const optional<string> bakedText = bBaked ? ModelImporterInternal::makeRetargetDigestText( *stage, *outFile ) : nullopt;
                        if ( bakedText.has_value() == false || writer.writeText( digestFile, *bakedText ) != AssetWriteResult::Written )
                        {
                            StringBuilder<constant::buffer::kMax512> problemBuilder;
                            problemBuilder.appendFormat( "retarget bake: '%#' could not be baked with '%#'", entry._retargetSourceClip, entry._retargetProfile );
                            inoutSummary._listProblem.push_back( problemBuilder.toString() );
                        }
                    }
                }
            }

            /** @brief 임포터 등록 줄의 전체 임포트입니다(`EditorImporterRegistration::_pfnImportAll`). */
            static bool importAll( const AssetPaths& assetPaths, WriteMode mode, AssetImportSummary& inoutSummary )
            {
                const AbsolutePath configPath = ModelImportConfig::makeDefaultConfigPath();
                ModelImportConfig  config;
                if ( config.loadFromFile( configPath ) == false )
                {
                    SW_LOG_ERROR_ID( "AssetImportEntry.CannotImportModelsWithout", "Cannot import models without the import config: %#", configPath.c_str() );
                    return false;
                }
                inoutSummary.append( ModelImporter::importAllModels( assetPaths, assetPaths.getRootFolderPath(), config, mode ) );
                return true;
            }

            /** @brief 임포터 등록 줄의 규칙 해석입니다. */
            static EditorImporterRegistration::ResolvedRule resolveRule( string_view assetID, const vector<AssetImportOverride>& listOverride )
            {
                EditorImporterRegistration::ResolvedRule resolved;
                ModelImportConfig                        config;
                if ( config.loadFromFile( ModelImportConfig::makeDefaultConfigPath() ) == false )
                {
                    resolved._error = "The model import rules cannot be read (see the log).";
                    return resolved;
                }
                const ModelImportRuleMatch match = config.resolveRule( assetID, listOverride );
                if ( match._bMatched )
                    resolved._ruleName = match._rule._name;
                resolved._error                         = match._error;
                resolved._rule                          = InstancedStruct{ InstancedStructOps::of<ModelImportRule>() };
                *resolved._rule.find<ModelImportRule>() = match._rule;
                return resolved;
            }
        };

        /**
         * @class ModelSourceImporter
         * @brief 모델 원본이 일괄 임포트에 제공하는 함수들입니다.
         */
        class ModelSourceImporter final : public AssetImportPipeline::ISourceImporter
        {
        public:
            /**
             * @brief @p assetPaths 는 부른 스레드가 찾아 넘긴 경로 상태다 — `importSource` 가 워커에서 돌아 서비스를 찾지 않는다.
             * @p hashInput 은 부른 쪽이 한 번 모은 재료다(`ModelImporter::ImportHashInput::collect` — 못 모으면 임포터를 만들기 전에 멈춘다).
             */
            ModelSourceImporter( const AssetPaths& assetPaths, const ModelImportConfig& config, ModelImporter::ImportHashInput hashInput, TaskSubsystem* pTaskManager )
                : _assetPaths{ assetPaths }
                , _config{ config }
                , _hashInput{ std::move( hashInput ) }
                , _pTaskManager{ pTaskManager }
            {
            }

            string_view getSourceFolderName() const override { return ModelImporter::kImportFolder; }
            string_view getDigestHeader() const override { return ModelImportUtil::kImportDigestHeader; }
            string_view getImportedLabel() const override { return "메시"; }
            uint64      findCodeDigest() const override { return CookCodeDigest::find( CookerID::ModelImport ); }
            /** @brief 결과 글이 자기 클립 · 머티리얼 · 텍스처의 에셋 경로를 적으므로 DDC 키에 에셋 경로를 넣는다. */
            bool         isImportedPathEmbedded() const override { return true; }
            void         collectImportedFiles( const AbsolutePath& importedPath, vector<AbsolutePath>& outListPath ) const override { ModelImporter::collectImportedFiles( importedPath, outListPath ); }
            bool         isSourceFile( string_view path ) const override { return ModelImportUtil::isSourceModel( path ); }
            AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override { return ModelImporter::makeImportedModelPath( contentRoot, sourcePath ); }
            uint64       computeSourceHash( const AbsolutePath& sourcePath, string_view assetPath, AssetImportInputList& outInput ) const override
            {
                ModelImportRule rule;
                if ( AssetImportPathFilter::tryResolveSourceRule( _config, sourcePath, assetPath, rule ) == false )
                    return 0; // 규칙이 겹치는 원본은 해시를 만들지 않는다(0 = 읽지 못함). 일괄 임포트가 그 원본을 문제로 알린다
                return ModelImporter::computeSourceHash( sourcePath, rule, _hashInput, outInput );
            }
            bool hasAllOutputs( const AbsolutePath& importedPath ) const override { return ModelImporter::hasAllOutputs( importedPath ); }
            /** @brief 규칙에 몸 메시(`body_surface`)가 있으면 그 메시의 임포트 결과(`transferBodySurface`)를 읽으므로 몸 메시를 임포트한 뒤에 직렬로 임포트합니다. */
            bool hasOrderDependency( const AbsolutePath& sourcePath, string_view assetPath ) const override
            {
                vector<AssetImportOverride> listOverride;
                if ( AssetImportPathFilter::readMetaOverrides( sourcePath, listOverride ) == false )
                    return false; // 서술 오류는 importSource 가 다시 만나 임포트를 멈춘다
                const ModelImportRuleMatch match = _config.resolveRule( assetPath, listOverride );
                return match.hasError() == false && match._rule._bodySurface.empty() == false; // 겹침 · 예외 오류는 importSource 가 전한다
            }
            [[nodiscard]] bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
            {
                ModelImportRule rule; // 맞는 규칙이 없으면 기본 규칙이 바탕이다
                if ( AssetImportPathFilter::tryResolveSourceRule( _config, sourcePath, assetPath, rule ) == false )
                    return false;
                return ModelImporter::importModel( _assetPaths, sourcePath, rule, importedPath, _pTaskManager );
            }

        private:
            const AssetPaths&              _assetPaths;
            const ModelImportConfig&       _config;
            ModelImporter::ImportHashInput _hashInput;
            TaskSubsystem* const           _pTaskManager; ///< 원본 하나의 클립을 나눠 돌 작업 시스템(빌림). nullptr 이면 부른 스레드가 차례로 돈다
        };
    } // namespace

    bool ModelImporter::readModelAsset( const AbsolutePath& sourcePath, const ModelImportRule& rule, ModelImportResult& outResult, TaskSubsystem* pTaskManager )
    {
        using Internal = ModelImporterInternal;
        outResult      = ModelImportResult{};
        vector<uint8>      bytes; // 소유자(`holder`)보다 오래 산다
        Internal::GltfData holder;
        if ( Internal::parseGltf( sourcePath, bytes, holder ) == false )
            return false;
        const cgltf_data& data = *holder._pData;

        vector<const cgltf_node*> listRoot;
        ModelImportGeometry::collectSceneRoots( data, listRoot );
        if ( ModelImportMaterial::readToonMaterials( data, sourcePath.str(), outResult._listToonMaterial, outResult._listIgnoredMaterialKey ) == false ||
             ModelImportVrm::readVrmAvatar( data, sourcePath.str(), outResult ) == false )
            return false;
        const bool bPBRSections = outResult._listToonMaterial.empty() && rule._bImportMaterials == SW_TRUE;
        if ( bPBRSections && ModelImportMaterial::readSectionPBRMaterials( data, sourcePath, outResult ) == false )
            return false;
        // 구간을 나누는 머티리얼 표(툰 또는 PBR)의 이름 — 비어 있으면 구간 없는 메시다.
        vector<string> listSectionMaterialName;
        for ( const ToonMaterialDef& toon : outResult._listToonMaterial )
        {
            listSectionMaterialName.push_back( toon._name );
        }
        for ( const ModelImportPBRMaterial& pbr : outResult._listPBRMaterial )
        {
            listSectionMaterialName.push_back( pbr._name );
        }

        if ( data.skins_count > 0 )
            return Internal::readSkinnedAsset( data, listRoot, listSectionMaterialName, rule, sourcePath, pTaskManager, outResult );
        return Internal::readStaticModel( data, listRoot, listSectionMaterialName, rule, sourcePath, outResult );
    }

    bool ModelImporter::importModel( const AssetPaths& assetPaths, const AbsolutePath& sourcePath, const ModelImportRule& rule, const AbsolutePath& outputPath, TaskSubsystem* pTaskManager )
    {
        ModelImportResult result{};
        if ( readModelAsset( sourcePath, rule, result, pTaskManager ) == false )
            return false;
        // 장비 메시 — 몸의 스킨 · 체형 모프를 옮겨 쓴다(쿠킹 단계 전이, 외형 피팅이 같은 체형을 장비에 베이크한다).
        if ( rule._bodySurface.empty() == false && ModelImporterInternal::transferBodySurface( ModelImporterInternal::hashCombineBakeSteps( rule, 0 ).makeKey<BodySurfaceTransfer>(), sourcePath.str(), rule, result._mesh ) == false )
            return false;

        // 임포스터는 메시를 쓰기 전에 굽는다 — 서술이 `.mesh` 에 든다(LOD 사슬의 마지막 단계).
        MeshImpostorBaker impostorBaker{};
        if ( ModelImporterInternal::bakeImpostor( rule, sourcePath.str(), result, impostorBaker ) == false )
            return false;

        // 옆 폴더는 임포트할 때마다 새로 쓴다. 규칙에서 빠진 클립과 사라진 부착 메시가 이전 파일로 남지 않게 하기 위해서다. 앞 판은 저널의 백업으로 옮겨 두고, 도중에 지면
        // 새로 쓴 것을 지우고 앞 판을 되돌린다(언리얼 DDC · 유니티 Library 처럼 반쯤 쓴 판을 남기지 않는다). 프로세스가 죽으면 다음 기동이 앞 판을 되돌린다.
        EditorFileTransaction transaction{ EditorFileTransaction::getDefaultJournalRoot(), "import model" };
        if ( transaction.begin() == false )
            return false;
        vector<AbsolutePath> listOldSideFile;
        // 옆 파일 목록이 모자라면 남은 앞 판 파일이 새 판에 섞이고, 하위 모델 자취가 모자라면 그 결과를 치운다 — 임포트하지 않는다.
        bool bSetAside = collectSideFiles( outputPath, listOldSideFile );
        // `.mesh` 와 곁 파일(`.fracture` · `.meshcollision`)은 그 자리에 둔 채 백업한다(원자적 바꿔 끼우기로 다시 쓴다 — 도는 동안 요청 로드가 없는 메시를 읽지 않게). 옆 파일은 앞 판에서도 먼저 지웠다.
        bSetAside = bSetAside && transaction.prepareOverwrite( outputPath );
        for ( const AbsolutePath& companionPath : ModelImporterInternal::makeCompanionPaths( outputPath ) )
        {
            bSetAside = bSetAside && transaction.prepareOverwrite( companionPath );
        }
        for ( size_t index = 0; bSetAside && index < listOldSideFile.size(); ++index )
        {
            bSetAside = transaction.setAside( listOldSideFile[index] );
        }
        // 이제 옆 폴더에서 이 모델의 것(다른 원본의 자취 밖)은 이번에 쓰는 것뿐이다 — 되돌리기가 그것을 지운다(죽은 뒤 기동의 되돌리기도).
        unordered_set<string> uniqueNested;
        bSetAside                     = bSetAside && ModelImporterInternal::collectNestedStems( outputPath, uniqueNested );
        const AbsolutePath sideFolder = makeImportedSideFolder( outputPath );
        vector<string>     listKeep( uniqueNested.begin(), uniqueNested.end() );
        bSetAside = bSetAside && transaction.recordFill( sideFolder, listKeep );
        // 꺼낸 이미지는 옮겨 두고 서술은 백업만 한다 — 산출물 표와 사람이 적은 임포트 예외가 다시 임포트해도 남는다.
        vector<AbsolutePath> listOldImage;
        bSetAside = bSetAside && ModelImporterInternal::collectExtractedImages( outputPath, listOldImage );
        for ( size_t index = 0; bSetAside && index < listOldImage.size(); ++index )
        {
            bSetAside = transaction.prepareOverwrite( AssetMeta::makePath( listOldImage[index] ) ) && transaction.setAside( listOldImage[index] );
        }
        // 형식 폴더와 텍스처 원본 폴더에는 손 에셋이 섞일 수 있다 — 옮겨 두고도 남은 파일은 모두 지킨다.
        vector<AbsolutePath> listFillFolder;
        for ( const string_view suffix : ModelImporterInternal::collectFormatSuffixes() )
        {
            listFillFolder.push_back( makeImportedFormatFolder( sideFolder, suffix ) );
        }
        const AbsolutePath imageFolder = ModelImporterInternal::findImageFolder( outputPath );
        if ( imageFolder.empty() == false )
            listFillFolder.push_back( imageFolder );
        for ( const AbsolutePath& folder : listFillFolder )
        {
            vector<AbsolutePath> listKept;
            bSetAside                   = bSetAside && ( FileUtil::isFolder( folder ) == false || EditorContentScan::collectFiles( folder, "", listKept, ScanDepth::Recursive ) );
            vector<string> listKeptStem = listKeep;
            for ( const AbsolutePath& kept : listKept )
            {
                listKeptStem.push_back( EditorFileTransaction::makeStemKey( kept.str() ) );
            }
            bSetAside = bSetAside && transaction.recordFill( folder, std::move( listKeptStem ) );
        }
        bool bWritten = bSetAside && ModelImporterInternal::writeImportedFiles( assetPaths, sourcePath, rule, outputPath, result, impostorBaker );
        for ( const AbsolutePath& oldImage : listOldImage )
        {
            if ( bWritten && FileUtil::isRegularFile( oldImage ) == false )
                bWritten = transaction.remove( AssetMeta::makePath( oldImage ) ); // 이번 판이 꺼내지 않은 이미지다
        }
        // 되돌리지 못한 것은 finish 가 알리고 저널이 남아 다음 기동이 다시 한다.
        return transaction.finish( bWritten ) == EditorFileTransaction::FinishResult::Committed;
    }

    void ModelImporter::importChangedSources( AssetSourceBatch& batch )
    {
        // 바뀐 원본만 임포트한다(루트 전체를 훑지 않는다). 스탬프를 쓰는 길은 `importAllModels` 와 같은 `AssetImportPipeline` 한 곳이라
        // 에디터에서 임포트한 것과 `App --import-models` 로 임포트한 것이 같은 판정을 받는다.
        const vector<AssetSourceBatchEntry> listEntry = batch.collectSourceEntries( []( string_view path )
        {
            if ( MeshAssetFormat::isMeshAssetPath( path ) )
                return AssetSourcePick::NotSource; // 산출물이다 — 캐시가 다시 읽는다
            // 원본 id(`raw/…` · 작업 도메인 사본 `scratch/raw/…`)만으로 정한다 — 디스크 자리는 일괄 임포트가 `AssetPaths::joinContentPath` 로 푼다.
            if ( AssetImportPipeline::isUnderSourceFolder( path, ModelImporter::kImportFolder ) )
                return AssetSourcePick::Source;
            SW_LOG_WARNING_ID( "ModelImporter.ModelSourcesMustUnder", "Model sources must be under `%#` to be imported: %#", ModelImporter::kImportFolder, path );
            return AssetSourcePick::Refused;
        } );
        // 규칙 파일이 없거나 깨졌으면 규칙 없이 임포트하지 않는다(결과가 말없이 바뀐다) — 로드가 오류를 남겼다.
        ModelImportConfig config{};
        if ( listEntry.empty() || config.loadFromFile( ModelImportConfig::makeDefaultConfigPath() ) == false )
            return;
        expected<ImportHashInput> hashInput = ImportHashInput::collect();
        if ( hashInput.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.HashInputUnreadable", "Model import skipped: %#", hashInput.error() );
            return;
        }
        const ModelSourceImporter importer{ batch._assetPaths, config, std::move( *hashInput ), batch._pTaskManager };
        AssetImportPipeline::importChangedSources( batch, listEntry, importer );
    }

    AssetImportSummary ModelImporter::importAllModels( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, const ModelImportConfig& config, WriteMode mode )
    {
        expected<ImportHashInput> hashInput = ImportHashInput::collect();
        if ( hashInput.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> problemBuilder;
            problemBuilder.appendFormat( "ModelImporter: %#", hashInput.error() );
            return AssetImportSummary::makeFailed( problemBuilder.toString() );
        }
        TaskSubsystem* const      pTaskManager = editor::EditorSubsystem::findSubsystem<TaskSubsystem>(); // 선택: 없으면 이 스레드가 직렬로 임포트한다(계약)
        const ModelSourceImporter importer{ assetPaths, config, std::move( *hashInput ), pTaskManager };
        AssetImportSummary        summary = AssetImportPipeline::importAll( contentRoot, importer, mode, pTaskManager );
        for ( const string& rule : config.findRulesMatchingNothing( summary._listSourcePath ) )
        {
            StringBuilder<constant::buffer::kMax512> problemBuilder;
            problemBuilder.appendFormat( "ModelImportConfig: rule %# matches no model source - its patterns are dead (a moved folder?)", rule );
            summary._listProblem.push_back( problemBuilder.toString() );
        }
        ModelImporterInternal::bakeRetargetedClips( assetPaths, contentRoot, mode, summary ); // 구울 원본 클립이 위에서 막 가져온 파일이다
        return summary;
    }

    AbsolutePath ModelImporter::makeImportedModelPath( const AbsolutePath& contentRoot, const AbsolutePath& rawModelPath )
    {
        return AssetImportPipeline::makeImportedPath( contentRoot, rawModelPath, ModelImporter::kImportFolder, MeshAssetFormat::kExtension );
    }

    AbsolutePath ModelImporter::makeImportedSideFolder( const AbsolutePath& importedMeshPath )
    {
        return importedMeshPath.removeExtension();
    }

    AbsolutePath ModelImporter::makeImportedFormatFolder( const AbsolutePath& sideFolder, string_view outputSuffix )
    {
        for ( const AssetImportedFolder& imported : ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules()._listImportedFolder )
        {
            const string_view formatFolder = imported._folder == kImportFolder ? imported.findFormatFolder( outputSuffix ) : string_view{};
            if ( formatFolder.empty() )
                continue;
            const optional<AbsolutePath> contentRoot = EditorPaths::findContentRootOf( sideFolder );
            const string                 sideID      = contentRoot.has_value() ? AssetPaths::toContentAssetID( *contentRoot, sideFolder.str() ) : string{};
            const string                 folderID    = sideID.empty() ? string{} : imported.makeFormatFolderID( sideID, formatFolder );
            return folderID.empty() ? sideFolder.join( formatFolder ) : AssetPaths::joinContentPath( *contentRoot, folderID );
        }
        return sideFolder;
    }

    AbsolutePath ModelImporter::makeImportedSkeletonPath( const AbsolutePath& sideFolder, string_view stem )
    {
        return ModelImportUtil::makeSidePath( makeImportedFormatFolder( sideFolder, Skeleton::kExtension ), stem, Skeleton::kExtension );
    }

    bool ModelImporter::collectImageMoves( const AbsolutePath& oldSourcePath, const AbsolutePath& newSourcePath, vector<pair<AbsolutePath, AbsolutePath>>& outListMove )
    {
        if ( ModelImportUtil::isSourceModel( oldSourcePath.str() ) == false || ModelImportUtil::isSourceModel( newSourcePath.str() ) == false )
            return true;
        const AbsolutePath oldFolder   = ModelImportMaterial::makeRawTextureFolder( oldSourcePath );
        const AbsolutePath newFolder   = ModelImportMaterial::makeRawTextureFolder( newSourcePath );
        const bool         bSameFolder = oldFolder == newFolder || newFolder.empty();
        if ( bSameFolder || FileUtil::isFolder( oldFolder ) == false )
            return true;
        vector<AbsolutePath> listFile;
        if ( EditorContentScan::collectSidecarFiles( oldFolder, listFile, ScanDepth::TopOnly ) == false )
            return false; // 훑기가 이유를 남겼다
        for ( const AbsolutePath& metaPath : listFile )
        {
            const AbsolutePath imagePath = oldFolder.join( PathUtil::getFileNamePart( AssetMeta::getSourcePath( metaPath.str() ) ) );
            if ( AssetImportPipeline::isExtractedSource( imagePath ) == false )
                continue;
            const AbsolutePath newImagePath = newFolder.join( PathUtil::getFileNamePart( imagePath.str() ) );
            if ( FileUtil::isRegularFile( imagePath ) )
                outListMove.emplace_back( imagePath, newImagePath );
            outListMove.emplace_back( metaPath, AssetMeta::makePath( newImagePath ) );
        }
        return true;
    }

    string ModelImporter::recordOutputIdentity( const AssetPaths& assetPaths, const AbsolutePath& outputPath )
    {
        string                    outputID = assetPaths.toAssetID( outputPath );
        const optional<AssetGUID> guid     = outputID.empty() ? nullopt : ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules().readIdentity( outputPath, outputID );
        if ( guid.has_value() )
            AssetIndex::record( *guid, outputID );
        return outputID;
    }

    bool ModelImporter::collectSideFiles( const AbsolutePath& importedMeshPath, vector<AbsolutePath>& outListPath )
    {
        outListPath.clear();
        const AbsolutePath sideFolder = makeImportedSideFolder( importedMeshPath );
        if ( FileUtil::isFolder( sideFolder ) )
        {
            unordered_set<string> uniqueNested;
            if ( FileUtil::collectFiles( sideFolder, "", outListPath, ScanDepth::Recursive ) == false || ModelImporterInternal::collectNestedStems( importedMeshPath, uniqueNested ) == false )
                return false; // 훑기가 이유를 남겼다
            if ( uniqueNested.empty() == false )
            {
                VectorUtil::removeIf( outListPath, [&uniqueNested]( const AbsolutePath& path )
                { return ModelImporterInternal::matchesStem( path.str(), uniqueNested ); } );
            }
        }
        // 형식 폴더의 결과는 폴더 직속뿐이다 — 하위 폴더는 옆 폴더 아래 다른 원본의 것이다. 뿌리 밖 모델은 옆 폴더 안이라 위에서 모았다.
        for ( const string_view suffix : ModelImporterInternal::collectFormatSuffixes() )
        {
            const AbsolutePath folder    = makeImportedFormatFolder( sideFolder, suffix );
            const bool         bSeparate = PathUtil::isPathUnderRoot( sideFolder.str(), folder.str(), RootInclusion::IncludeRoot ) == false && FileUtil::isFolder( folder );
            if ( bSeparate && EditorContentScan::collectFiles( folder, suffix, outListPath, ScanDepth::TopOnly ) == false )
                return false;
        }
        VectorUtil::sort( outListPath );
        return true;
    }

    AbsolutePath ModelImporter::makeClipDataPath( const AbsolutePath& sourcePath )
    {
        return sourcePath.removeExtension().appendSuffix( ModelImportUtil::kClipDataSuffix );
    }

    expected<ModelImporter::ImportHashInput> ModelImporter::ImportHashInput::collect()
    {
        ImportHashInput                       input;
        const unique_ptr<EngineDefaultAssets> pDefaultAssets = EngineDefaultAssets::load();
        if ( pDefaultAssets == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "the engine default assets (material templates) could not be read", "EngineDefaultAssets" } );
        if ( AssetIO::readTextAsset( AssetID{ pDefaultAssets->_toonMaterialTemplate.get() }, input._toonTemplateText ) == false )
            return unexpected( Error{ Error::Type::NotFound, "the toon material template could not be read", pDefaultAssets->_toonMaterialTemplate.get() } );
        if ( AssetIO::readTextAsset( AssetID{ pDefaultAssets->_pbrMaterialTemplate.get() }, input._pbrTemplateText ) == false )
            return unexpected( Error{ Error::Type::NotFound, "the PBR material template could not be read", pDefaultAssets->_pbrMaterialTemplate.get() } );
        return input;
    }

    uint64 ModelImporter::computeSourceHash( const AbsolutePath& sourcePath, const ModelImportRule& rule, const ImportHashInput& input, AssetImportInputList& outInput )
    {
        vector<uint8> bytes;
        if ( AssetSourceLocator::readBytes( sourcePath, bytes ) == false )
            return 0;

        StringBuilder<constant::buffer::kMax64> versionText;
        versionText.appendFormat( "importer=%#;format=%#;recenter=%#;clip=%#", ModelImportUtil::kImporterVersion, MeshAssetFormat::kVersion,
                                  static_cast<uint32>( rule._recenter ), AnimationClip::kVersion );
        // 칸마다 길이를 앞에 두어 이웃 칸과 경계가 섞이지 않게 한다(글은 `Hasher::add` 가 길이를 넣는다).
        Hasher hasher;
        hasher.add( static_cast<uint64>( bytes.size() ) );
        hasher.add( bytes.data(), bytes.size() );
        hasher.add( versionText.view(), TextCase::Exact );
        // 이동은 실수 값 그대로 섞는다. 문자열로 반올림하면 작은 변경이 같은 해시가 된다.
        for ( const float32 translation : rule._arrTranslation )
        {
            hasher.add( translation );
        }
        hasher.add( rule.makeAnimationHashText(), TextCase::Exact );
        // VRM 이면 아바타 파일 형식 버전도 섞는다. 그 형식만 바뀌었을 때 VRM 원본만 다시 임포트하게 한다(임포터 버전을 올리면 모든 모델이 어긋난다).
        const bool bVrm = ModelImportVrm::containsVrmExtension( bytes );
        if ( bVrm )
        {
            StringBuilder<constant::buffer::kMax256> avatarTextBuilder;
            avatarTextBuilder.appendFormat( "avatar=%#", VrmAvatarDef::kVersion );
            hasher.add( avatarTextBuilder.view(), TextCase::Exact );
        }
        // 모델 옆 머티리얼을 찍어 내는 견본(VRM 은 툰, 그 밖은 PBR)도 섞는다 — 견본에 프로퍼티 · 스위치를 더하면 이미 쓴 머티리얼도 다시 써야 한다.
        const string& templateText = bVrm ? input._toonTemplateText : input._pbrTemplateText;
        if ( templateText.empty() )
        {
            SW_LOG_ERROR_ID( "ModelImporter.MaterialTemplateUnreadable", "Model '%#': the material template could not be read - the import stamp cannot be computed", sourcePath.str() );
            return 0;
        }
        hasher.add( templateText, TextCase::Exact );
        uint64 hash = ModelImporterInternal::hashCombineBakeSteps( rule, hasher.finish() ).getHash();
        // 임포스터 아틀라스는 쿠킹 묶음마다 변형을 함께 굽는다(`writeImpostorAtlas`) — 표의 형식 · 접미사를 바꾸면 임포스터 모델만 다시 굽는다.
        if ( rule._impostor.has_value() )
        {
            vector<TextureFormatFamily> listCookFamily;
            if ( TextureFormatFamily::tryResolveEngineCookFamilies( listCookFamily ) == false )
                return 0;
            hash = TextureImporter::mixCookFamiliesHash( hash, listCookFamily );
        }
        // 장비 메시는 몸 메시의 스킨 · 체형 모프를 옮겨 쓴다 — 몸을 다시 임포트했으면 장비도 어긋남이다(DDC 열쇠도 몸마다 갈린다). 몸은 의존 순서로 먼저 임포트된다.
        if ( rule._bodySurface.empty() == false )
        {
            vector<uint8> bodyBytes;
            if ( AssetIO::readBinaryAsset( AssetID{ rule._bodySurface }, ByteRange::whole(), bodyBytes ) == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.BodySurfaceUnreadable", "Model '%#': body mesh '%#' could not be read - the import stamp cannot be computed", sourcePath.str(), rule._bodySurface.c_str() );
                return 0;
            }
            hasher = Hasher{ hash };
            hasher.add( static_cast<uint64>( bodyBytes.size() ) );
            hasher.add( bodyBytes.data(), bodyBytes.size() );
            hash = hasher.finish();
            outInput.addAsset( rule._bodySurface ); // 에셋 입력 — GUID 로 적혀 몸 메시를 옮겨도 감시 임포트가 이 장비를 다시 대조한다
        }
        // 결과 글은 산출물의 GUID(원본 GUID 에서 난다, `recordOutputIdentity`)와 리맵한 머티리얼을 적는다 — 어느 쪽이 바뀌어도 다시 임포트하고, 다른 GUID 로 구운 DDC 항목을 받지 않는다.
        AssetMeta sourceMeta;
        if ( AssetImportPathFilter::readSourceMeta( sourcePath, sourceMeta ) == false )
            return 0; // 읽기가 이유를 남겼다
        hasher = Hasher{ hash };
        hasher.add( sourceMeta._guid, TextCase::Exact );
        for ( const AssetMaterialRemap& remap : sourceMeta._listMaterialRemap )
        {
            hasher.add( remap._slot, TextCase::Exact );
            hasher.add( remap._material, TextCase::Exact );
        }
        hash = hasher.finish();
        // 부가 데이터(클립 반복, 알림, 커브)를 고쳐도 다시 임포트해야 한다.
        vector<uint8>      clipDataBytes;
        const AbsolutePath clipDataPath = makeClipDataPath( sourcePath );
        outInput._listFile.push_back( clipDataPath ); // 없어도 자리를 적는다(입력 기록) — 새로 만들어도 다시 임포트한다
        const bool   bHasClipData = FileUtil::exists( clipDataPath ) && FileUtil::readFile( clipDataPath, clipDataBytes ).has_value() && clipDataBytes.empty() == false;
        const size_t clipDataSize = bHasClipData ? clipDataBytes.size() : 0; // 없으면 길이 0 을 넣어 다음 칸(옆 파일)과 경계가 남는다
        hasher                    = Hasher{ hash };
        hasher.add( static_cast<uint64>( clipDataSize ) );
        hasher.add( clipDataBytes.data(), clipDataSize );

        // 버퍼 · 이미지를 옆 파일로 둘 수 있다. 그 바이트가 바뀌어도 어긋남이어야 한다(이미지는 텍스처 원본으로 꺼낸다). data URI 는 이미 본문에 있다.
        return ModelImportUtil::mixExternalFiles( sourcePath, bytes, hasher.finish(), outInput._listFile );
    }

    void ModelImporter::collectImportedFiles( const AbsolutePath& importedMeshPath, vector<AbsolutePath>& outListPath )
    {
        // 메시가 없어도(손으로 지웠다) 남은 옆 폴더 · 곁 파일(파쇄 · 충돌)은 이 원본의 결과다.
        if ( FileUtil::isRegularFile( importedMeshPath ) )
            outListPath.push_back( importedMeshPath );
        for ( const AbsolutePath& companionPath : ModelImporterInternal::makeCompanionPaths( importedMeshPath ) )
        {
            if ( FileUtil::isRegularFile( companionPath ) )
                outListPath.push_back( companionPath );
        }
        vector<AbsolutePath> listFile;
        (void)collectSideFiles( importedMeshPath, listFile );                              // 모자란 목록이면 `hasAllOutputs` 가 false 라 결과 해시가 0 이다 — 다음 대조가 다시 임포트한다
        (void)ModelImporterInternal::collectExtractedImages( importedMeshPath, listFile ); // 빠진 이미지는 결과 해시가 어긋나 다시 임포트한다
        outListPath.insert( outListPath.end(), listFile.begin(), listFile.end() );
    }

    bool ModelImporter::hasAllOutputs( const AbsolutePath& importedMeshPath )
    {
        vector<AbsolutePath> listFile;
        if ( collectSideFiles( importedMeshPath, listFile ) == false )
            return false; // 모자란 목록으로 "다 있다" 고 답하지 않는다
        const AbsolutePath imageFolder = ModelImporterInternal::findImageFolder( importedMeshPath );
        if ( imageFolder.empty() )
            return true;                                                                                                // 뿌리 밖 결과는 이미지를 꺼내지 않는다
        const AbsolutePath contentRoot = EditorPaths::findContentRootOf( importedMeshPath ).value_or( AbsolutePath{} ); // 이미지 폴더를 찾았으면 뿌리도 있다
        for ( const AbsolutePath& file : listFile )
        {
            string     text;
            const bool bImagesMissing = StringUtil::endsWith( file.str(), ".material" ) && FileUtil::readTextFile( file, text ).has_value() && ModelImporterInternal::hasImageSources( contentRoot, imageFolder, text ) == false;
            if ( bImagesMissing )
                return false;
        }
        return true;
    }

    SW_EDITOR_REGISTER( EditorImporterRegistration, Model, { "Model", 0 }, &ModelImporterInternal::importAll, nullptr, ModelImporter::kImportFolder, &ModelImporter::importChangedSources, &ModelImporterInternal::resolveRule,
                        &ModelMaterialExtract::collectSlots, &ModelMaterialExtract::extract );
} // namespace sw::editor
