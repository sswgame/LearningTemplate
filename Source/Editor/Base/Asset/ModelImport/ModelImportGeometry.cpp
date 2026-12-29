/**
 * @file ModelImportGeometry.cpp
 * @brief 모델 임포트의 glTF 읽기 · 좌표계 변환 · 프리미티브 합치기 · 스킨 영향 · 모프 타깃 · 삼각형 전개입니다.
 */
#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ModelImportGeometry.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include <meshoptimizer.h>

// 구현은 이 TU 한 곳에서 펼친다. `parseDocument` 가 cgltf 안의 jsmn 으로 토큰을 먼저 센다.
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#undef CGLTF_IMPLEMENTATION // cgltf 의 구현 절에는 포함 가드가 없다. 유니티 묶음의 뒤 TU(ModelImportUtil · ModelImporter)가 cgltf.h 를 다시 읽어도 구현을 또 펼치지 않게 한다

namespace sw::editor
{
    /** @brief 프리미티브의 속성 접근자입니다. UV · 색 · 관절 · 가중치는 첫 번째 세트만 읽습니다. 없는 속성은 nullptr 입니다. */
    struct ModelImportGeometry::PrimitiveAccessors
    {
        const cgltf_accessor* _pPosition{ nullptr };
        const cgltf_accessor* _pNormal{ nullptr };
        const cgltf_accessor* _pUV{ nullptr };
        const cgltf_accessor* _pColor{ nullptr };
        const cgltf_accessor* _pJoint{ nullptr };
        const cgltf_accessor* _pWeight{ nullptr };
    };

    namespace
    {
        // meshoptimizer 를 정적으로 링크하면 이 모듈의 사본이 따로 있어 여기서도 건다. DLL 하나를 나눠 쓰면 엔진이 건 것과 같은 Core 함수를 다시 적는다(에디터를 내려도 남는 주소다).
        // 출처: https://github.com/zeux/meshoptimizer/blob/v1.3/src/meshoptimizer.h
        [[maybe_unused]] const bool s_bLibraryAllocatorRouted = []
        {
            meshopt_setAllocator( &Memory::allocate, &Memory::free );
            return true;
        }();

        struct ModelImportGeometryInternal
        {
            static constexpr int32 kColumn2Z     = 10; ///< 열 우선 4×4 행렬(glTF)의 원소 번호 — 셋째 열의 z
            static constexpr int32 kTranslationX = 12; ///< 넷째 열(이동)
            static constexpr int32 kTranslationY = 13;
            static constexpr int32 kTranslationZ = 14;

            /** @brief 파일 바이트 안에서 glTF JSON 이 놓인 자리입니다(GLB 면 JSON 청크, 아니면 파일 전체). */
            struct GltfJSONSpan
            {
                size_t _jsonOffset{ 0 };
                size_t _jsonSize{ 0 };
                bool   _bGlb{ false };
            };

            /** @brief JSON 자리를 찾습니다. GLB 인데 첫 청크가 JSON 이 아니거나 범위를 벗어나면 false 입니다(고치지 않고 cgltf 가 알리게 한다). */
            [[nodiscard]] static bool tryGetJSONSpan( const vector<uint8>& bytes, GltfJSONSpan& outSpan )
            {
                // GLB 머리(마법 수 · 판 · 길이) 뒤 첫 청크 머리(길이 · 종류)다. 모자란 파일은 0 을 읽어 GLB 가 아니다.
                ByteReader   reader( bytes.data(), bytes.size() );
                const uint32 magic  = reader.readUint32();
                outSpan._bGlb       = bytes.size() >= ModelImportGeometry::kGlbHeaderSize + ModelImportGeometry::kGlbChunkHeaderSize && magic == ModelImportGeometry::kGlbMagic;
                outSpan._jsonOffset = 0;
                outSpan._jsonSize   = bytes.size();
                if ( outSpan._bGlb == false )
                    return true;
                if ( reader.skipBytes( ModelImportGeometry::kGlbHeaderSize - sizeof( uint32 ) ) == false )
                    return false;
                const uint32 jsonSize  = reader.readUint32();
                const uint32 chunkType = reader.readUint32();
                if ( chunkType != ModelImportGeometry::kGlbJSONChunkType )
                    return false;
                outSpan._jsonOffset = ModelImportGeometry::kGlbHeaderSize + ModelImportGeometry::kGlbChunkHeaderSize;
                outSpan._jsonSize   = jsonSize;
                return outSpan._jsonOffset + outSpan._jsonSize <= bytes.size();
            }

            /** @brief 노드마다 부모 번호 표를 만듭니다(노드 수 = 부모 없음). 읽지 못하는 자식 번호가 있으면 false 입니다. */
            [[nodiscard]] static bool collectParents( const JSONValue& root, vector<size_t>& outListParent )
            {
                const JSONValue nodes     = root.get( "nodes" );
                const size_t    nodeCount = nodes.isArray() ? nodes.size() : 0;
                outListParent.assign( nodeCount, nodeCount ); // nodeCount = 부모 없음
                for ( size_t nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
                {
                    const JSONValue children   = nodes.at( nodeIndex ).get( "children" );
                    const size_t    childCount = children.isArray() ? children.size() : 0;
                    for ( size_t childSlot = 0; childSlot < childCount; ++childSlot )
                    {
                        const optional<uint64> childIndex = children.at( childSlot ).read<uint64>();
                        if ( childIndex.has_value() == false )
                            return false;
                        if ( *childIndex < nodeCount )
                            outListParent[*childIndex] = nodeIndex;
                    }
                }
                return true;
            }

            /** @brief 장면마다 루트 목록에서 부모가 있는 노드를 최상위 조상으로 바꾸고 중복을 지웁니다. 바꾼 항목 수를 더합니다. 읽지 못하는 번호가 있으면 false 입니다. */
            [[nodiscard]] static bool promoteSceneNodes( const JSONValue& root, const vector<size_t>& listParent, uint32& outPromotedCount )
            {
                const size_t    nodeCount  = listParent.size();
                const JSONValue scenes     = root.get( "scenes" );
                const size_t    sceneCount = scenes.isArray() ? scenes.size() : 0;
                for ( size_t sceneIndex = 0; sceneIndex < sceneCount; ++sceneIndex )
                {
                    const JSONValue sceneNodes = scenes.at( sceneIndex ).get( "nodes" );
                    if ( sceneNodes.isArray() == false )
                        continue;

                    vector<uint64>        listRoot;
                    unordered_set<uint64> uniqueRoot; // 루트마다 목록을 훑지 않는다(장면 노드 수의 제곱). 목록은 처음 나온 순서다
                    bool                  bPromoted = false;
                    for ( size_t slot = 0; slot < sceneNodes.size(); ++slot )
                    {
                        const optional<uint64> listedSlot = sceneNodes.at( slot ).read<uint64>();
                        if ( listedSlot.has_value() == false )
                            return false;
                        const uint64 listedIndex = *listedSlot;
                        uint64       rootIndex   = listedIndex;
                        for ( size_t step = 0; rootIndex < nodeCount && listParent[rootIndex] != nodeCount && step < nodeCount; ++step )
                        {
                            rootIndex = listParent[rootIndex];
                        }
                        if ( rootIndex != listedIndex )
                        {
                            ++outPromotedCount;
                            bPromoted = true;
                        }
                        if ( uniqueRoot.insert( rootIndex ).second )
                            listRoot.push_back( rootIndex );
                    }
                    if ( bPromoted == false )
                        continue;
                    sceneNodes.setArray();
                    for ( const uint64 rootIndex : listRoot )
                    {
                        sceneNodes.appendElement().setUint( rootIndex );
                    }
                }
                return true;
            }

            /** @brief 고친 JSON 글로 파일 바이트를 다시 만듭니다. GLB 청크는 4 바이트 정렬이고 JSON 청크는 공백으로 채운다. BIN 청크 이하는 그대로 옮긴다. */
            static vector<uint8> rewriteBytes( const vector<uint8>& bytes, const GltfJSONSpan& span, const string& json )
            {
                vector<uint8> rewrittenBytes;
                if ( span._bGlb == false )
                {
                    StringUtil::assignBytes( rewrittenBytes, json );
                    return rewrittenBytes;
                }
                const size_t paddedJSONSize = ( json.size() + 3 ) & ~size_t{ 3 };
                const size_t tailOffset     = span._jsonOffset + span._jsonSize;
                const size_t totalSize      = span._jsonOffset + paddedJSONSize + ( bytes.size() - tailOffset );
                rewrittenBytes.reserve( totalSize );
                ByteReader   header( bytes.data(), bytes.size() );
                const uint32 version = header.skipBytes( sizeof( uint32 ) ) ? header.readUint32() : 0u; // GLB 머리의 판 — 길이는 tryGetJSONSpan 이 맞췄다
                ByteOrderCodec::appendUint32( rewrittenBytes, ModelImportGeometry::kGlbMagic );
                ByteOrderCodec::appendUint32( rewrittenBytes, version );
                ByteOrderCodec::appendUint32( rewrittenBytes, static_cast<uint32>( totalSize ) );
                ByteOrderCodec::appendUint32( rewrittenBytes, static_cast<uint32>( paddedJSONSize ) );
                ByteOrderCodec::appendUint32( rewrittenBytes, ModelImportGeometry::kGlbJSONChunkType );
                rewrittenBytes.insert( rewrittenBytes.end(), reinterpret_cast<const uint8*>( json.data() ), reinterpret_cast<const uint8*>( json.data() ) + json.size() );
                rewrittenBytes.resize( span._jsonOffset + paddedJSONSize, static_cast<uint8>( ' ' ) );
                rewrittenBytes.insert( rewrittenBytes.end(), bytes.begin() + static_cast<ptrdiff_t>( tailOffset ), bytes.end() );
                return rewrittenBytes;
            }

            /** @brief 열 우선 4x4(glTF) 행렬로 점을 변환합니다. */
            static float3 transformPoint( const float32 ( &arrMatrix )[ModelImportUtil::kMatrixFloatCount], const float3& point )
            {
                return float3{ arrMatrix[0] * point._x + arrMatrix[4] * point._y + arrMatrix[8] * point._z + arrMatrix[ModelImportGeometryInternal::kTranslationX],
                               arrMatrix[1] * point._x + arrMatrix[5] * point._y + arrMatrix[9] * point._z + arrMatrix[ModelImportGeometryInternal::kTranslationY],
                               arrMatrix[2] * point._x + arrMatrix[6] * point._y + arrMatrix[ModelImportGeometryInternal::kColumn2Z] * point._z + arrMatrix[ModelImportGeometryInternal::kTranslationZ] };
            }

            /** @brief 열 우선 4x4 행렬의 왼쪽 위 3x3 행렬식을 구합니다. 음수면 노드가 거울상이므로 삼각형 감김이 뒤집힙니다. */
            static float32 computeDeterminant3( const float32 ( &arrMatrix )[ModelImportUtil::kMatrixFloatCount] )
            {
                const float3 column0{ arrMatrix[0], arrMatrix[1], arrMatrix[2] };
                const float3 column1{ arrMatrix[4], arrMatrix[5], arrMatrix[6] };
                const float3 column2{ arrMatrix[8], arrMatrix[9], arrMatrix[ModelImportGeometryInternal::kColumn2Z] };
                return column0.dot( column1.cross( column2 ) );
            }

            /** @brief 방향(차이 벡터)을 변환합니다. 3x3 만 곱하고 정규화하지 않습니다. 모프 위치 차이에 씁니다. */
            static float3 transformDirection( const float32 ( &arrMatrix )[ModelImportUtil::kMatrixFloatCount], const float3& direction )
            {
                return float3{ arrMatrix[0] * direction._x + arrMatrix[4] * direction._y + arrMatrix[8] * direction._z,
                               arrMatrix[1] * direction._x + arrMatrix[5] * direction._y + arrMatrix[9] * direction._z,
                               arrMatrix[2] * direction._x + arrMatrix[6] * direction._y + arrMatrix[ModelImportGeometryInternal::kColumn2Z] * direction._z };
            }

            /**
             * @brief 프리미티브의 모프 타깃(POSITION, NORMAL 차이)을 @p inoutMesh 의 같은 이름 타깃에 더합니다. 모든 타깃 배열은 현재 정점 수에 맞춥니다(없는 정점은 0).
             * @details 차이는 방향이므로 노드 변환의 3x3 만 곱하고 엔진 공간(X 뒤집기)으로 옮긴다. 타깃이 적은 접근자를 읽지 못하면 false 입니다.
             */
            static bool appendMorphTargets( const cgltf_primitive& primitive, const cgltf_mesh* pSourceMesh, const float32 ( &arrWorld )[ModelImportUtil::kMatrixFloatCount], uint32 baseVertex, cgltf_size vertexCount, ModelImportUtil::ImportMesh& inoutMesh )
            {
                const size_t totalCount = inoutMesh._listVertex.size();
                // 이름 → 번호를 한 번 색인한다 — 모프마다 이름 목록을 훑지 않는다(모프 수의 제곱). 새 이름은 목록 끝에 붙는다(순서 그대로).
                unordered_map<hashed_string, size_t> mapMorphIndex;
                for ( size_t morphIndex = 0; morphIndex < inoutMesh._listMorphName.size(); ++morphIndex )
                {
                    mapMorphIndex.emplace( inoutMesh._listMorphName[morphIndex], morphIndex );
                }
                for ( cgltf_size targetIndex = 0; targetIndex < primitive.targets_count; ++targetIndex )
                {
                    const hashed_string name       = ModelImportUtil::makeMorphTargetName( pSourceMesh, targetIndex );
                    const auto          foundIter  = mapMorphIndex.find( name );
                    const bool          bFound     = foundIter != mapMorphIndex.end();
                    const size_t        getIndexOf = bFound ? foundIter->second : inoutMesh._listMorphName.size();
                    if ( bFound == false )
                    {
                        mapMorphIndex.emplace( name, getIndexOf );
                        inoutMesh._listMorphName.push_back( name );
                        inoutMesh._listMorphPosition.emplace_back( totalCount, float3{} );
                        inoutMesh._listMorphNormal.emplace_back( totalCount, float3{} );
                    }
                    const cgltf_morph_target& target    = primitive.targets[targetIndex];
                    const cgltf_accessor*     pPosition = nullptr;
                    const cgltf_accessor*     pNormal   = nullptr;
                    for ( cgltf_size attributeIndex = 0; attributeIndex < target.attributes_count; ++attributeIndex )
                    {
                        if ( target.attributes[attributeIndex].type == cgltf_attribute_type_position )
                            pPosition = target.attributes[attributeIndex].data;
                        else if ( target.attributes[attributeIndex].type == cgltf_attribute_type_normal )
                            pNormal = target.attributes[attributeIndex].data;
                    }
                    // 타깃이 적지 않은 속성(노멀 없는 타깃)은 차이 0 이다(glTF 규약). 적은 접근자는 통째로 읽고, 못 읽으면 임포트가 실패한다.
                    vector<float32> listPositionValue;
                    vector<float32> listNormalValue;
                    if ( unpackOptionalFloats( pPosition, 3, vertexCount, listPositionValue ) == false || unpackOptionalFloats( pNormal, 3, vertexCount, listNormalValue ) == false )
                        return false;
                    vector<float3>& listPosition = inoutMesh._listMorphPosition[getIndexOf];
                    vector<float3>& listNormal   = inoutMesh._listMorphNormal[getIndexOf];
                    listPosition.resize( totalCount );
                    listNormal.resize( totalCount );
                    for ( cgltf_size vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex )
                    {
                        if ( listPositionValue.empty() == false )
                            listPosition[baseVertex + vertexIndex] = ModelImportUtil::convertToEngineSpace( transformDirection( arrWorld, float3{ &listPositionValue[vertexIndex * 3] } ) );
                        if ( listNormalValue.empty() == false )
                            listNormal[baseVertex + vertexIndex] = ModelImportUtil::convertToEngineSpace( ModelImportGeometry::transformNormal( arrWorld, float3{ &listNormalValue[vertexIndex * 3] }, ModelImportGeometry::NormalVector::Delta ) );
                    }
                }
                // 이 프리미티브에 없는 타깃도 정점 수를 맞춘다(차이 0).
                for ( size_t targetIndex = 0; targetIndex < inoutMesh._listMorphName.size(); ++targetIndex )
                {
                    inoutMesh._listMorphPosition[targetIndex].resize( totalCount );
                    inoutMesh._listMorphNormal[targetIndex].resize( totalCount );
                }
                return true;
            }

            /** @brief `unpackFloats` 의 선택 속성판입니다. 접근자가 없으면 빈 배열로 true(부르는 쪽이 뜻을 정한다), 원소가 @p elementCount 보다 적으면 오류입니다. */
            static bool unpackOptionalFloats( const cgltf_accessor* pAccessor, cgltf_size componentCount, cgltf_size elementCount, vector<float32>& outListValue )
            {
                outListValue.clear();
                if ( pAccessor == nullptr )
                    return true; // 원본이 적지 않은 선택 속성이다 — 부르는 쪽이 그 뜻(노멀 계산 · 흰색 · 차이 0)을 정한다
                if ( ModelImportUtil::unpackFloats( pAccessor, componentCount, outListValue ) == false )
                    return false;
                if ( pAccessor->count < elementCount )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFAccessorElementsPrimitive", "glTF accessor has %# elements, the primitive has %# vertices", static_cast<uint32>( pAccessor->count ), static_cast<uint32>( elementCount ) );
                    outListValue.clear();
                    return false;
                }
                return true;
            }

            /** @brief 프리미티브의 속성 접근자를 종류별로 찾습니다. */
            static ModelImportGeometry::PrimitiveAccessors findPrimitiveAccessors( const cgltf_primitive& primitive )
            {
                ModelImportGeometry::PrimitiveAccessors accessors{};
                for ( cgltf_size attributeIndex = 0; attributeIndex < primitive.attributes_count; ++attributeIndex )
                {
                    const cgltf_attribute& attribute = primitive.attributes[attributeIndex];
                    if ( attribute.type == cgltf_attribute_type_position )
                        accessors._pPosition = attribute.data;
                    else if ( attribute.type == cgltf_attribute_type_normal )
                        accessors._pNormal = attribute.data;
                    else if ( attribute.type == cgltf_attribute_type_texcoord && attribute.index == 0 )
                        accessors._pUV = attribute.data;
                    else if ( attribute.type == cgltf_attribute_type_color && attribute.index == 0 )
                        accessors._pColor = attribute.data;
                    else if ( attribute.type == cgltf_attribute_type_joints && attribute.index == 0 )
                        accessors._pJoint = attribute.data;
                    else if ( attribute.type == cgltf_attribute_type_weights && attribute.index == 0 )
                        accessors._pWeight = attribute.data;
                }
                return accessors;
            }

            /** @brief 프리미티브 머티리얼의 기본색(색 굽기가 켜졌을 때)을 읽습니다. 기본색 텍스처의 이름이 처음 보이면 @p inoutMesh 에 적습니다. */
            static float4 readPrimitiveBaseColor( const cgltf_primitive& primitive, ModelImportUtil::ImportMesh& inoutMesh )
            {
                float4 baseColor{ 1.0f, 1.0f, 1.0f, 1.0f };
                if ( primitive.material != nullptr && primitive.material->has_pbr_metallic_roughness != 0 )
                {
                    const cgltf_pbr_metallic_roughness& pbr = primitive.material->pbr_metallic_roughness;
                    if ( inoutMesh._bBakeMaterialColor )
                        baseColor = float4{ pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2], pbr.base_color_factor[3] };
                    const cgltf_texture* pTexture  = pbr.base_color_texture.texture;
                    const bool           bHasImage = pTexture != nullptr && pTexture->image != nullptr;
                    if ( bHasImage && inoutMesh._baseColorTextureURI.empty() )
                    {
                        const utf8* pUri               = pTexture->image->uri != nullptr ? pTexture->image->uri : pTexture->image->name;
                        inoutMesh._baseColorTextureURI = pUri != nullptr ? pUri : "(embedded image)";
                    }
                }
                return baseColor;
            }

            /** @brief 프리미티브의 정점을 속성 접근자 단위로 통째로 읽어 월드 · 좌표계 변환을 적용해 @p inoutMesh 에 더합니다. 못 읽은 접근자가 있으면 오류를 남기고 false 입니다. */
            static bool appendPrimitiveVertices( const cgltf_primitive& primitive, const ModelImportGeometry::PrimitiveAccessors& accessors, const float32 ( &arrWorld )[ModelImportUtil::kMatrixFloatCount], const ModelImportUtil::SkinBinding* pSkin, ModelImportUtil::ImportMesh& inoutMesh )
            {
                // 정점 속성은 접근자 단위로 통째로 읽는다 — 정점 하나씩 읽다 실패한 칸을 0 · 흰색으로 남기지 않는다(못 읽으면 임포트가 실패한다).
                const cgltf_size vertexCount = accessors._pPosition->count;
                vector<float32>  listPosition;
                vector<float32>  listNormal;
                vector<float32>  listUV;
                vector<float32>  listColor;
                vector<float32>  listWeight;
                const cgltf_size colorComponentCount = accessors._pColor != nullptr ? cgltf_num_components( accessors._pColor->type ) : 0;
                const bool       bSkinnedPrimitive   = pSkin != nullptr && accessors._pJoint != nullptr && accessors._pWeight != nullptr;
                const bool       bAttributesRead     = ModelImportUtil::unpackFloats( accessors._pPosition, 3, listPosition ) && unpackOptionalFloats( accessors._pNormal, 3, vertexCount, listNormal ) &&
                                                       unpackOptionalFloats( accessors._pUV, 2, vertexCount, listUV ) &&
                                                       unpackOptionalFloats( accessors._pColor, colorComponentCount, vertexCount, listColor ) &&
                                                       ( bSkinnedPrimitive == false || unpackOptionalFloats( accessors._pWeight, ModelImportUtil::kInfluenceCount, vertexCount, listWeight ) );
                if ( bAttributesRead == false )
                    return false;

                const float4 baseColor = readPrimitiveBaseColor( primitive, inoutMesh );
                for ( cgltf_size vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex )
                {
                    ModelImportUtil::ImportVertex vertex;
                    vertex._position = ModelImportUtil::convertToEngineSpace( transformPoint( arrWorld, float3{ &listPosition[vertexIndex * 3] } ) );

                    // 노멀이 없는 원본은 아래에서 면 노멀로 채운다(`_bHasNormal`).
                    if ( listNormal.empty() == false )
                    {
                        vertex._normal     = ModelImportUtil::convertToEngineSpace( ModelImportGeometry::transformNormal( arrWorld, float3{ &listNormal[vertexIndex * 3] }, ModelImportGeometry::NormalVector::Unit ) );
                        vertex._bHasNormal = vertex._normal.getLength() > MathUtil::kEpsilon;
                    }

                    if ( listUV.empty() == false )
                        vertex._uv = float2{ listUV[vertexIndex * 2], listUV[vertexIndex * 2 + 1] };

                    // COLOR_0 는 vec3 이거나 vec4 다. vec3 이면 알파는 1 이고, 색이 없는 원본은 흰색(곱의 항등원)이다.
                    float32 arrColor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };
                    for ( cgltf_size component = 0; component < colorComponentCount; ++component )
                    {
                        arrColor[component] = listColor[vertexIndex * colorComponentCount + component];
                    }
                    vertex._color = float4{ baseColor._x * arrColor[0], baseColor._y * arrColor[1], baseColor._z * arrColor[2], baseColor._w * arrColor[3] };

                    if ( bSkinnedPrimitive )
                    {
                        if ( readSkinInfluence( *pSkin, accessors._pJoint, &listWeight[vertexIndex * ModelImportUtil::kInfluenceCount], vertexIndex, vertex ) == false )
                            return false;
                    }
                    else if ( pSkin != nullptr )
                    {
                        vertex._arrJoint[0] = pSkin->_rigidBone;
                    }
                    inoutMesh._listVertex.push_back( vertex );
                }
                return true;
            }

            /** @brief 정점 하나의 JOINTS_0 과 미리 읽은 WEIGHTS_0(@p pWeight, `kInfluenceCount` 개)를 본 번호와 합이 1 인 가중치로 바꿉니다. 관절 번호를 읽지 못하면 false 입니다. */
            static bool readSkinInfluence( const ModelImportUtil::SkinBinding& skin, const cgltf_accessor* pJoint, const float32* pWeight, cgltf_size vertexIndex, ModelImportUtil::ImportVertex& inoutVertex )
            {
                // 관절 번호는 정수 접근자라 정점마다 읽는다. 못 읽으면 가중치 0 으로 두지 않고 임포트가 실패한다.
                cgltf_uint arrJoint[ModelImportUtil::kInfluenceCount]{};
                if ( cgltf_accessor_read_uint( pJoint, vertexIndex, arrJoint, ModelImportUtil::kInfluenceCount ) == 0 )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.GlTFJOINTSVertexCould", "glTF JOINTS_0 of vertex %# could not be read", static_cast<uint32>( vertexIndex ) );
                    return false;
                }
                float32 weightSum = 0.0f;
                for ( uint32 influence = 0; influence < ModelImportUtil::kInfluenceCount; ++influence )
                {
                    const bool bValid                 = arrJoint[influence] < skin._listJointToBone.size() && skin._listJointToBone[arrJoint[influence]] >= 0;
                    inoutVertex._arrJoint[influence]  = bValid ? static_cast<uint16>( skin._listJointToBone[arrJoint[influence]] ) : 0u;
                    inoutVertex._arrWeight[influence] = bValid ? MathUtil::max( pWeight[influence], 0.0f ) : 0.0f;
                    weightSum += inoutVertex._arrWeight[influence];
                }
                if ( weightSum <= MathUtil::kEpsilon )
                {
                    inoutVertex._arrJoint[0]  = skin._rigidBone;
                    inoutVertex._arrWeight[0] = 1.0f;
                    for ( uint32 influence = 1; influence < ModelImportUtil::kInfluenceCount; ++influence )
                    {
                        inoutVertex._arrWeight[influence] = 0.0f;
                    }
                    return true;
                }
                for ( float32& weight : inoutVertex._arrWeight )
                {
                    weight /= weightSum;
                }
                return true;
            }

            /** @brief 임포트 정점을 RHI 정점으로 바꿉니다. 노멀이 없던 정점은 @p faceNormal 을 받습니다. */
            static MeshVertex makeMeshVertex( const ModelImportUtil::ImportVertex& source, const float3& faceNormal )
            {
                return MeshVertex::make( source._position, source._bHasNormal ? source._normal : faceNormal, source._uv, source._color );
            }

            /** @brief 정점의 본 영향을 메시 스킨 정점으로 바꿉니다. */
            static MeshSkinVertex makeSkinVertex( const ModelImportUtil::ImportVertex& source )
            {
                MeshSkinVertex skin{};
                for ( uint32 influence = 0; influence < ModelImportUtil::kInfluenceCount; ++influence )
                {
                    skin._arrJoint[influence]  = source._arrJoint[influence];
                    skin._arrWeight[influence] = source._arrWeight[influence];
                }
                return skin;
            }
        };
    } // namespace

    float3 ModelImportGeometry::transformNormal( const float32 ( &arrMatrix )[ModelImportUtil::kMatrixFloatCount], const float3& normal, NormalVector type )
    {
        const float3  column0{ arrMatrix[0], arrMatrix[1], arrMatrix[2] };
        const float3  column1{ arrMatrix[4], arrMatrix[5], arrMatrix[6] };
        const float3  column2{ arrMatrix[8], arrMatrix[9], arrMatrix[ModelImportGeometryInternal::kColumn2Z] };
        const float3  cofactor0   = column1.cross( column2 );
        const float3  cofactor1   = column2.cross( column0 );
        const float3  cofactor2   = column0.cross( column1 );
        const float32 determinant = column0.dot( cofactor0 );
        const float32 sign        = determinant < 0.0f ? -1.0f : 1.0f;
        const float3  transformed = ( cofactor0 * normal._x + cofactor1 * normal._y + cofactor2 * normal._z ) * sign;
        switch ( type )
        {
            case NormalVector::Unit:
            {
                return transformed.normalizedOr( float3{}, MathUtil::kEpsilon );
            }
            case NormalVector::Delta:
            {
                // 여인수 행렬은 단위 노멀을 |행렬식|^(2/3) 만큼 늘린다(균등 스케일 s 에서 s²). 바탕 노멀은 정규화되므로 차이도 그만큼 나눠 같은 눈금에 둔다.
                constexpr float32 kNormalScaleExponent = 2.0f / 3.0f;
                const float32     magnitude            = MathUtil::abs( determinant );
                // 퇴화(행렬식 0 · 비유한)만 거른다 — 작은 균등 스케일(0.01 → 행렬식 1e-6)도 이 식이 되돌리는 대상이라 `kEpsilon` 문턱을 쓰지 않는다.
                return ( magnitude > 0.0f ) == false ? float3{} : transformed * ( 1.0f / MathUtil::pow( magnitude, kNormalScaleExponent ) );
            }
        }
        return transformed;
    }

    bool ModelImportGeometry::appendPrimitive( const cgltf_primitive& primitive, const cgltf_mesh* pSourceMesh, const float32 ( &arrWorld )[ModelImportUtil::kMatrixFloatCount], const ModelImportUtil::SkinBinding* pSkin,
                                               ModelImportUtil::ImportMesh& inoutMesh )
    {
        if ( primitive.type != cgltf_primitive_type_triangles )
        {
            SW_LOG_WARNING_ID( "ModelImporter.SkippingNonTrianglePrimitive", "Skipping a non-triangle primitive (type %#)", static_cast<uint32>( primitive.type ) );
            ++inoutMesh._skippedPrimitiveCount;
            return true;
        }

        const PrimitiveAccessors accessors = ModelImportGeometryInternal::findPrimitiveAccessors( primitive );
        if ( accessors._pPosition == nullptr || accessors._pPosition->count == 0 )
        {
            SW_LOG_WARNING_ID( "ModelImporter.SkippingPrimitiveWithoutPositions", "Skipping a primitive without positions" );
            ++inoutMesh._skippedPrimitiveCount;
            return true;
        }
        const uint32     baseVertex  = static_cast<uint32>( inoutMesh._listVertex.size() );
        const cgltf_size vertexCount = accessors._pPosition->count;
        if ( ModelImportGeometryInternal::appendPrimitiveVertices( primitive, accessors, arrWorld, pSkin, inoutMesh ) == false )
            return false;
        if ( ModelImportGeometryInternal::appendMorphTargets( primitive, pSourceMesh, arrWorld, baseVertex, vertexCount, inoutMesh ) == false )
            return false;
        return appendPrimitiveTriangles( primitive, pSourceMesh, arrWorld, baseVertex, vertexCount, inoutMesh );
    }

    bool ModelImportGeometry::appendPrimitiveTriangles( const cgltf_primitive& primitive, const cgltf_mesh* pSourceMesh, const float32 ( &arrWorld )[ModelImportUtil::kMatrixFloatCount], uint32 baseVertex,
                                                        cgltf_size vertexCount, ModelImportUtil::ImportMesh& inoutMesh )
    {
        const cgltf_size indexCount   = primitive.indices != nullptr ? primitive.indices->count : vertexCount;
        const bool       bSwapWinding = ModelImportGeometryInternal::computeDeterminant3( arrWorld ) >= 0.0f;
        uint32           brokenCount  = 0;
        for ( cgltf_size triangleStart = 0; triangleStart + 2 < indexCount; triangleStart += 3 )
        {
            uint32 arrCorner[3]{};
            bool   bInRange = true;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                // 프리미티브 정점 수와 견준다. 더한 뒤 uint32 로 줄이면 큰 인덱스가 감겨 다른 프리미티브의 정점을 가리킨다.
                const cgltf_size index = primitive.indices != nullptr ? cgltf_accessor_read_index( primitive.indices, triangleStart + corner ) : triangleStart + corner;
                bInRange               = bInRange && index < vertexCount;
                arrCorner[corner]      = baseVertex + static_cast<uint32>( index );
            }
            if ( bInRange == false )
            {
                ++brokenCount;
                continue;
            }
            inoutMesh._listIndex.push_back( arrCorner[0] );
            inoutMesh._listIndex.push_back( bSwapWinding ? arrCorner[2] : arrCorner[1] );
            inoutMesh._listIndex.push_back( bSwapWinding ? arrCorner[1] : arrCorner[2] );
            inoutMesh._listTriangleMaterial.push_back( primitive.material );
            inoutMesh._listTriangleSourceMesh.push_back( pSourceMesh );
        }
        if ( brokenCount == 0 )
            return true;
        SW_LOG_ERROR_ID( "ModelImporter.GlTFIndexOutOfRange", "glTF 메시 '%#' 의 삼각형 %# 개가 프리미티브 정점 %# 개 밖을 가리킵니다", pSourceMesh != nullptr && pSourceMesh->name != nullptr ? pSourceMesh->name : "",
                         brokenCount, static_cast<uint32>( vertexCount ) );
        return false;
    }

    uint32 ModelImportGeometry::promoteSceneRootsToTopAncestor( vector<uint8>& inoutBytes )
    {
        using Internal = ModelImportGeometryInternal;
        Internal::GltfJSONSpan span{};
        if ( Internal::tryGetJSONSpan( inoutBytes, span ) == false )
            return 0;

        // 읽지 못하는 JSON 은 그대로 두고 cgltf 가 알리게 한다.
        JSONDocument document{ TextCase::Exact }; // glTF 키는 명세대로 철자 그대로다
        if ( document.parse( string_view( reinterpret_cast<const utf8*>( inoutBytes.data() ) + span._jsonOffset, span._jsonSize ) ) == false )
            return 0;
        const JSONValue root = document.getRoot();
        if ( root.isObject() == false )
            return 0;

        vector<size_t> listParent;
        uint32         promotedCount = 0;
        if ( Internal::collectParents( root, listParent ) == false || Internal::promoteSceneNodes( root, listParent, promotedCount ) == false )
            return 0; // 읽지 못하는 번호 — 고치지 않고 cgltf 가 알리게 한다
        if ( promotedCount == 0 )
            return promotedCount;

        const expected<string> rewrittenJSON = document.dump();
        if ( rewrittenJSON.has_value() == false )
            return 0; // 다시 쓰지 못하는 글 — 고치지 않고 cgltf 가 알리게 한다
        vector<uint8> rewrittenBytes = Internal::rewriteBytes( inoutBytes, span, *rewrittenJSON );
        inoutBytes.swap( rewrittenBytes );
        return promotedCount;
    }

    cgltf_result ModelImportGeometry::parseDocument( const cgltf_options& params, const vector<uint8>& bytes, string_view sourcePath, cgltf_data*& pOutData )
    {
        pOutData = nullptr;
        ModelImportGeometryInternal::GltfJSONSpan span{};
        if ( ModelImportGeometryInternal::tryGetJSONSpan( bytes, span ) )
        {
            constexpr ReadLimits kLimits      = ReadLimits::forDocument();
            const bool           bBytesWithin = kLimits.allowsByteCount( span._jsonSize );
            int                  tokenCount   = 0; // 음수(깨진 JSON)는 cgltf 가 알린다
            if ( bBytesWithin )
            {
                jsmn_parser counter;
                jsmn_init( &counter );
                tokenCount = jsmn_parse( &counter, reinterpret_cast<const char*>( bytes.data() ) + span._jsonOffset, span._jsonSize, nullptr, 0 );
            }
            const bool bTokensWithin = tokenCount <= 0 || kLimits.allowsCounted( static_cast<uint64>( tokenCount ) );
            if ( bBytesWithin == false || bTokensWithin == false )
            {
                SW_LOG_ERROR_ID( "ModelImportGeometry.GlTFTooLarge", "glTF '%#': JSON 이 문서 상한(%# 바이트 · 토큰 %# 개)을 넘는다(%# 바이트 · 토큰 %# 개)", sourcePath, ReadLimits::kMaxDocumentByteCount,
                                 ReadLimits::kMaxDocumentNodeCount, static_cast<uint64>( span._jsonSize ), tokenCount );
                return cgltf_result_out_of_memory;
            }
        }
        // JSON 자리를 찾지 못한 GLB 머리는 cgltf 가 알린다.
        return cgltf_parse( &params, bytes.data(), bytes.size(), &pOutData );
    }

    void ModelImportGeometry::applyRule( const ModelImportRule& rule, ModelImportUtil::ImportMesh& inoutMesh )
    {
        const float3 translation = ModelImportUtil::convertToEngineSpace( float3{ rule._arrTranslation } );
        if ( translation.getLength() > 0.0f )
        {
            for ( ModelImportUtil::ImportVertex& vertex : inoutMesh._listVertex )
            {
                vertex._position = vertex._position + translation;
            }
        }

        const ModelRecenter recenter = rule._recenter;
        if ( recenter == ModelRecenter::None || inoutMesh._listIndex.empty() )
            return;

        float3 minimum = inoutMesh._listVertex[inoutMesh._listIndex[0]]._position;
        float3 maximum = minimum;
        for ( const uint32 index : inoutMesh._listIndex )
        {
            minimum = float3::min( minimum, inoutMesh._listVertex[index]._position );
            maximum = float3::max( maximum, inoutMesh._listVertex[index]._position );
        }
        const float32 offsetY = recenter == ModelRecenter::BottomCenter ? -minimum._y : 0.0f;
        const float3  offset{ -( minimum._x + maximum._x ) * 0.5f, offsetY, -( minimum._z + maximum._z ) * 0.5f };
        for ( ModelImportUtil::ImportVertex& vertex : inoutMesh._listVertex )
        {
            vertex._position = vertex._position + offset;
        }
    }

    bool ModelImportGeometry::appendNode( const cgltf_node& node, ModelImportUtil::ImportMesh& inoutMesh )
    {
        if ( node.mesh != nullptr )
        {
            float32 arrWorld[ModelImportUtil::kMatrixFloatCount]{};
            cgltf_node_transform_world( &node, arrWorld );
            for ( cgltf_size primitiveIndex = 0; primitiveIndex < node.mesh->primitives_count; ++primitiveIndex )
            {
                if ( appendPrimitive( node.mesh->primitives[primitiveIndex], node.mesh, arrWorld, nullptr, inoutMesh ) == false )
                    return false;
            }
        }
        for ( cgltf_size childIndex = 0; childIndex < node.children_count; ++childIndex )
        {
            if ( node.children[childIndex] != nullptr && appendNode( *node.children[childIndex], inoutMesh ) == false )
                return false;
        }
        return true;
    }

    void ModelImportGeometry::collectSceneRoots( const cgltf_data& data, vector<const cgltf_node*>& outListRoot )
    {
        outListRoot.clear();
        const cgltf_scene* pScene = data.scene != nullptr ? data.scene : ( data.scenes_count > 0 ? &data.scenes[0] : nullptr );
        if ( pScene != nullptr )
        {
            for ( cgltf_size nodeIndex = 0; nodeIndex < pScene->nodes_count; ++nodeIndex )
            {
                if ( pScene->nodes[nodeIndex] != nullptr )
                    outListRoot.push_back( pScene->nodes[nodeIndex] );
            }
            return;
        }
        for ( cgltf_size nodeIndex = 0; nodeIndex < data.nodes_count; ++nodeIndex )
        {
            if ( data.nodes[nodeIndex].parent == nullptr )
                outListRoot.push_back( &data.nodes[nodeIndex] );
        }
    }

    void ModelImportGeometry::optimizeTriangleRange( ModelImportUtil::ImportMesh& inoutMesh, size_t begin, size_t end )
    {
        if ( end <= begin || inoutMesh._listVertex.empty() )
            return;
        uint32*      pIndex      = inoutMesh._listIndex.data() + begin * 3;
        const size_t indexCount  = ( end - begin ) * 3;
        const size_t vertexCount = inoutMesh._listVertex.size();
        meshopt_optimizeVertexCache( pIndex, pIndex, indexCount, vertexCount );
        meshopt_optimizeOverdraw( pIndex, pIndex, indexCount, inoutMesh._listVertex[0]._position.data(), vertexCount, sizeof( ModelImportUtil::ImportVertex ), kOverdrawThreshold );
    }

    void ModelImportGeometry::makeMeshData( ModelImportUtil::ImportMesh& inoutMesh, uint32 skinBoneCount, MeshAssetData& outData )
    {
        // 메시 전체를 한 묶음으로 최적화한다 — 구간이 있는 메시는 묶음마다 최적화하고 순서를 지켜 펼친다(populateMaterialSections · makeMeshDataInOrder).
        optimizeTriangleRange( inoutMesh, 0, inoutMesh._listIndex.size() / 3 );
        makeMeshDataInOrder( inoutMesh, skinBoneCount, outData );
    }

    void ModelImportGeometry::makeMeshDataInOrder( const ModelImportUtil::ImportMesh& inoutMesh, uint32 skinBoneCount, MeshAssetData& outData )
    {
        outData = MeshAssetData{};
        if ( inoutMesh._listIndex.empty() )
            return;
        const vector<uint32>& listIndex = inoutMesh._listIndex;

        // 원본 정점을 처음 쓰인 순서로 한 번씩 싣는다(정점 읽기 순서가 삼각형 순서를 따른다 — meshopt 의 정점 가져오기 최적화와 같은 순서).
        // 노멀이 없는 원본 정점만 삼각형마다 나눈다 — 면 노멀이 삼각형마다 다르다. 형상 정점 순서(`CharacterMeshUtil::makeWeldedGeometry`)는
        // 풀어 쓰던 때와 같다: 위치가 처음 나오는 모서리에서 그 정점이 처음 만들어진다.
        vector<uint32> listSourceToOutput( inoutMesh._listVertex.size(), constant::invalid_index::kUint32 );
        vector<uint32> listOutputSource; // 출력 정점마다 원본 정점(모프 차이를 옮길 때 쓴다)
        outData._listVertex.reserve( inoutMesh._listVertex.size() );
        outData._listIndex.reserve( listIndex.size() );
        if ( skinBoneCount > 0 )
            outData._listSkinVertex.reserve( inoutMesh._listVertex.size() );
        for ( size_t triangleStart = 0; triangleStart + 2 < listIndex.size(); triangleStart += 3 )
        {
            const ModelImportUtil::ImportVertex* arrCorner[3] = { &inoutMesh._listVertex[listIndex[triangleStart]], &inoutMesh._listVertex[listIndex[triangleStart + 1]],
                                                                  &inoutMesh._listVertex[listIndex[triangleStart + 2]] };
            const float3                         faceNormal   = ( arrCorner[1]->_position - arrCorner[0]->_position ).cross( arrCorner[2]->_position - arrCorner[0]->_position ).normalizedOr( float3{}, MathUtil::kEpsilon );
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                const uint32 source  = listIndex[triangleStart + corner];
                const bool   bShared = arrCorner[corner]->_bHasNormal;
                if ( bShared && listSourceToOutput[source] != constant::invalid_index::kUint32 )
                {
                    outData._listIndex.push_back( listSourceToOutput[source] );
                    continue;
                }
                const uint32 output = static_cast<uint32>( outData._listVertex.size() );
                if ( bShared )
                    listSourceToOutput[source] = output;
                outData._listIndex.push_back( output );
                outData._listVertex.push_back( ModelImportGeometryInternal::makeMeshVertex( *arrCorner[corner], faceNormal ) );
                listOutputSource.push_back( source );
                if ( skinBoneCount > 0 )
                    outData._listSkinVertex.push_back( ModelImportGeometryInternal::makeSkinVertex( *arrCorner[corner] ) );
            }
        }

        // 모프 타깃 — 출력 정점마다 그 원본 정점의 차이 중 움직이는 것만 싣는다. 얼굴 타깃은 메시의 작은 일부만 옮긴다.
        constexpr float32 kMinimumDelta = 1e-7f;
        for ( size_t targetIndex = 0; targetIndex < inoutMesh._listMorphName.size(); ++targetIndex )
        {
            MeshMorphTarget target{};
            target._name = inoutMesh._listMorphName[targetIndex];
            for ( uint32 output = 0; output < listOutputSource.size(); ++output )
            {
                const float3& position = inoutMesh._listMorphPosition[targetIndex][listOutputSource[output]];
                const float3& normal   = inoutMesh._listMorphNormal[targetIndex][listOutputSource[output]];
                if ( position.getLengthSquared() <= kMinimumDelta && normal.getLengthSquared() <= kMinimumDelta )
                    continue;
                target._listDelta.push_back( MeshMorphTarget::Delta{ output, position, normal } );
            }
            outData._listMorphTarget.push_back( std::move( target ) );
        }
    }

    bool ModelImportGeometry::tryMakeLODLevels( const BakeStepKey<MeshLODLevel>& /*key*/, const ModelImportUtil::ImportMesh& mesh, const ModelImportRule& rule, string_view sourcePath, uint32 skinBoneCount, vector<MeshLODLevel>& outListLevel )
    {
        outListLevel.clear();
        if ( rule._listLOD.empty() )
            return true;
        const size_t sourceIndexCount = mesh._listIndex.size();
        const size_t vertexCount      = mesh._listVertex.size();
        // meshopt 의 오차는 메시 크기에 대한 비율이다. 이 배율을 곱해 메시 공간 거리로 싣는다(meshoptimizer.h `meshopt_simplifyScale`).
        const float32 errorScale    = meshopt_simplifyScale( mesh._listVertex[0]._position.data(), vertexCount, sizeof( ModelImportUtil::ImportVertex ) );
        float32       previousError = 0.0f;
        for ( size_t lodIndex = 0; lodIndex < rule._listLOD.size(); ++lodIndex )
        {
            const ModelImportLODRule& lodRule             = rule._listLOD[lodIndex];
            const size_t              sourceTriangleCount = sourceIndexCount / 3;
            const size_t              targetIndexCount    = MathUtil::max( static_cast<size_t>( static_cast<float32>( sourceTriangleCount ) * lodRule._triangleRatio ), size_t{ 1 } ) * 3;
            // 펼치기는 인덱스 메시를 받는다 — 정점은 원본 그대로, 인덱스만 단순화한 것으로 바꾼다(단순화는 정점을 옮기지 않고 고른다).
            ModelImportUtil::ImportMesh simplified{};
            simplified._listVertex = mesh._listVertex;
            simplified._listIndex.resize( sourceIndexCount );
            float32      resultError = 0.0f;
            const size_t indexCount  = meshopt_simplify( simplified._listIndex.data(), mesh._listIndex.data(), sourceIndexCount, mesh._listVertex[0]._position.data(), vertexCount,
                                                         sizeof( ModelImportUtil::ImportVertex ), targetIndexCount, lodRule._maxError, 0, &resultError );
            const bool   bReduced    = 0 < indexCount && indexCount < sourceIndexCount;
            if ( bReduced == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.GlTFLODRuleKept", "glTF '%#': LOD %# of rule '%#' kept %# of %# indices - adjust triangle_ratio / max_error for this model", sourcePath, lodIndex + 1,
                                 rule._name.c_str(), indexCount, sourceIndexCount );
                outListLevel.clear();
                return false;
            }
            simplified._listIndex.resize( indexCount );
            optimizeTriangleRange( simplified, 0, indexCount / 3 );
            MeshAssetData expanded{};
            makeMeshDataInOrder( simplified, skinBoneCount, expanded );
            MeshLODLevel level{};
            level._listVertex     = std::move( expanded._listVertex );
            level._listIndex      = std::move( expanded._listIndex );
            level._listSkinVertex = std::move( expanded._listSkinVertex );
            // 단계는 원본에서 따로 줄여 거친 단계의 오차가 앞 단계보다 작게 나올 수 있다. 앞 단계와의 최대를 적어 단계 순서와 오차 순서를 맞춘다(`Mesh::setLODs`).
            level._error  = MathUtil::max( resultError * errorScale, previousError );
            previousError = level._error;
            SW_LOG_INFO_ID( "ModelImporter.GlTFLODTrianglesError", "glTF '%#': LOD %# has %# of %# triangles (error %#)", sourcePath, lodIndex + 1, indexCount / 3, sourceIndexCount / 3, level._error );
            outListLevel.push_back( std::move( level ) );
        }
        return true;
    }
} // namespace sw::editor
