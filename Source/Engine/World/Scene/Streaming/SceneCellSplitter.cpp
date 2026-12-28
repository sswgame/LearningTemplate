#include "pch.h"

#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct SceneCellSplitterInternal
        {
            /**
             * @brief 셀 배치를 정할 때의 오브젝트입니다 — 계층의 루트입니다. 자식은 루트의 셀을 따른다(부착은 같은 셀 안의 참조여야 한다).
             * @details 루트가 늘 올라 있거나 씬 컴포넌트가 없으면(자리가 없다) 기본 묶음입니다.
             */
            static const GameObject* getPlacementRoot( const GameObject* pObject )
            {
                const GameObject* pRoot = pObject;
                while ( pRoot->getParent() != nullptr )
                {
                    pRoot = pRoot->getParent();
                }
                return pRoot;
            }

            /**
             * @brief 오브젝트 @p pObject 와 그 자식 중 다른 씬 오브젝트가 아닌 것(중첩 프리팹 부품)을 앞 순서로 @p visit 에 넘깁니다.
             * @details 붙은 씬 오브젝트는 제 씬 오브젝트 차례에 따로 본다(같은 셀이다). @p visit 가 false 를 돌려주면 멈추고 false 입니다.
             */
            template <typename FVisit>
            static bool forEachPartObject( const GameObject* pObject, const unordered_set<const GameObject*>& gameObjectSet, const FVisit& visit )
            {
                if ( visit( pObject ) == false )
                    return false;
                vector<GameObject*> children;
                pObject->getChildren( children );
                for ( const GameObject* pChild : children )
                {
                    if ( gameObjectSet.count( pChild ) == 0 && forEachPartObject( pChild, gameObjectSet, visit ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 오브젝트 @p pObject 와 그 부품(`forEachPartObject`)의 경계를 @p inoutBounds 에 더합니다. */
            static void includeObjectBounds( const GameObject* pObject, const unordered_set<const GameObject*>& gameObjectSet, StreamingCellBounds& inoutBounds )
            {
                (void)forEachPartObject( pObject, gameObjectSet, [&inoutBounds]( const GameObject* pPart )
                {
                    for ( const Component* pComponent : pPart->getComponents() )
                    {
                        AABB       box{};
                        const bool bSceneComponent = pComponent != nullptr && pComponent->isSceneComponent();
                        if ( bSceneComponent == false || static_cast<const SceneComponent*>( pComponent )->tryComputeStreamingBounds( box ) == false )
                            continue;
                        inoutBounds.include( StreamingCellBounds{ box._min._x, box._min._z, box._max._x, box._max._z } );
                    }
                    return true;
                } );
            }

            /**
             * @brief 오브젝트 @p pObject 와 그 부품(`forEachPartObject`)이 가리키는 것을 @p inoutReferencedIDs 에 모읍니다(`ObjectStateSerializer::collectReferencedIDs`).
             * @return 상태를 쓰지 못한 오브젝트가 있으면 오류를 남기고 false 입니다. 참조 목록이 비어 셀을 넘는 참조가 검사를 지나면 쿠킹본에서 참조가 끊긴다.
             */
            [[nodiscard]] static bool collectReferences( const GameObject* pObject, const unordered_set<const GameObject*>& gameObjectSet, const ObjectSavedIDMap& savedIDMap, string_view scenePath,
                                                         vector<uint64>& inoutReferencedIDs )
            {
                return forEachPartObject( pObject, gameObjectSet, [&savedIDMap, &inoutReferencedIDs, scenePath]( const GameObject* pPart )
                {
                    if ( ObjectStateSerializer::collectReferencedIDs( pPart, &savedIDMap, inoutReferencedIDs ) )
                        return true;
                    SW_LOG_ERROR_ID( "SceneCellSplitter.SceneCookReferencesUnread", "Scene cook: '%#' - the state of '%#' could not be written, so its references cannot be checked against cells", scenePath,
                                     pPart->getName().c_str() );
                    return false;
                } );
            }

            /**
             * @brief 지어 둔 오브젝트마다 셀 · 경계 · 플래그를 정하고, 그 오브젝트가 가리키는 다른 씬 오브젝트(파일 id)를 모읍니다.
             * @return 씬 오브젝트가 지어지지 않았거나 상태를 쓰지 못했으면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool collectCellRecords( const SceneDocument& doc, const StreamingCellGrid& grid, const unordered_map<uint64, GameObject*>& objectByFileID, const ObjectSavedIDMap& savedIDMap,
                                                          string_view scenePath, vector<StreamingCellObjectRecord>& outRecords, vector<StreamingCellReference>& outReferences )
            {
                outRecords.reserve( doc._gameObjectNodes.size() );
                unordered_set<const GameObject*> gameObjectSet;
                for ( const auto& [fileID, pObject] : objectByFileID )
                {
                    gameObjectSet.insert( pObject );
                }
                vector<const GameObject*>                             roots; // 레코드마다 배치 루트
                unordered_map<const GameObject*, StreamingCellBounds> rootBoundsMap;
                vector<uint64>                                        referencedIDs;
                for ( const SceneDocument::GameObjectNode& gameObjectNode : doc._gameObjectNodes )
                {
                    const auto objectIt = objectByFileID.find( gameObjectNode._fileID );
                    if ( objectIt == objectByFileID.end() )
                    {
                        SW_LOG_ERROR_ID( "SceneCellSplitter.SceneCookGameObjectNot", "Scene cook: entity '%#' of '%#' was not built - it cannot be placed in a cell", gameObjectNode._name, scenePath );
                        return false;
                    }
                    const GameObject*         pObject    = objectIt->second;
                    const GameObject*         pRoot      = getPlacementRoot( pObject );
                    const SceneComponent*     pRootScene = pRoot->getPrimarySceneComponent();
                    StreamingCellObjectRecord record{};
                    record._objectID      = gameObjectNode._fileID;
                    record._bAlwaysLoaded = pObject->isAlwaysLoaded() || pRoot->isAlwaysLoaded() || pRootScene == nullptr;
                    record._cell          = pRootScene != nullptr ? grid.computeCell( pRootScene->getWorldPosition() ) : StreamingCellCoord{};
                    if ( record._bAlwaysLoaded == false )
                    {
                        includeObjectBounds( pObject, gameObjectSet, record._bounds );
                        rootBoundsMap[pRoot].include( record._bounds );
                    }
                    roots.push_back( pRoot );
                    outRecords.push_back( record );

                    referencedIDs.clear();
                    if ( collectReferences( pObject, gameObjectSet, savedIDMap, scenePath, referencedIDs ) == false )
                        return false;
                    for ( const uint64 referencedObjectID : referencedIDs )
                    {
                        const auto targetIt = savedIDMap.find( referencedObjectID );
                        // 파일에 없는 대상(중첩 프리팹 부품)은 그 주인 씬 오브젝트와 함께 지어진다 — 씬 오브젝트 사이의 참조만 본다. 자기 자신도 뺀다.
                        if ( targetIt == savedIDMap.end() || targetIt->second == gameObjectNode._fileID )
                            continue;
                        outReferences.push_back( StreamingCellReference{ gameObjectNode._fileID, targetIt->second } );
                    }
                }
                // 격자보다 훨씬 큰 계층은 어느 셀에도 맞지 않는다 — 늘 올린다(자식은 루트를 따르므로 계층마다 정한다).
                for ( size_t index = 0; index < outRecords.size(); ++index )
                {
                    if ( outRecords[index]._bAlwaysLoaded || grid.countCoveredCells( rootBoundsMap[roots[index]] ) <= StreamingCellGrid::kMaxCoveredCells )
                        continue;
                    outRecords[index]._bAlwaysLoaded = true;
                    SW_LOG_INFO_ID( "SceneCellSplitter.SceneCookGameObjectTooLarge", "Scene cook: '%#' - entity '%#' covers more than %# cells and stays always loaded", scenePath, roots[index]->getName().c_str(),
                                    StreamingCellGrid::kMaxCoveredCells );
                }
                return true;
            }

            /** @brief 셀을 넘는 참조마다 오류를 남깁니다. */
            static void reportCrossCellViolations( const vector<StreamingCellReference>& violations, const unordered_map<uint64, GameObject*>& objectByFileID, string_view scenePath )
            {
                for ( const StreamingCellReference& violation : violations )
                {
                    const auto fromIt = objectByFileID.find( violation._fromObjectID );
                    const auto toIt   = objectByFileID.find( violation._toObjectID );
                    SW_LOG_ERROR_ID( "SceneCellSplitter.SceneCookGameObjectId", "Scene cook: '%#' - entity '%#' (id %#) refers to '%#' (id %#) in another cell; mark the target always loaded or move it", scenePath,
                                     fromIt != objectByFileID.end() ? fromIt->second->getName().c_str() : "?", violation._fromObjectID,
                                     toIt != objectByFileID.end() ? toIt->second->getName().c_str() : "?", violation._toObjectID );
                }
            }

            /** @brief 기본 목록에 늘 올라 있는 씬 오브젝트를 남기고 나머지를 셀로 옮깁니다. 셀은 z, x, 레이어 수, 레이어 이름 오름차순, 셀 안의 씬 오브젝트는 문서 순서다(결정적). 좌표 + 레이어 집합이 셀 하나다. */
            static void splitIntoCells( SceneDocument& inoutDoc, const vector<StreamingCellObjectRecord>& records )
            {
                vector<SceneDocument::GameObjectNode> bases;
                vector<SceneDocument::StreamingCell>  cells;
                unordered_map<string, size_t>         cellIndexMap;
                for ( size_t gameObjectIndex = 0; gameObjectIndex < inoutDoc._gameObjectNodes.size(); ++gameObjectIndex )
                {
                    SceneDocument::GameObjectNode&   gameObjectNode = inoutDoc._gameObjectNodes[gameObjectIndex];
                    const StreamingCellObjectRecord& record         = records[gameObjectIndex];
                    if ( record._bAlwaysLoaded )
                    {
                        bases.push_back( std::move( gameObjectNode ) );
                        continue;
                    }
                    // 셀 키 → 목록 인덱스 — 씬 오브젝트마다 셀 목록을 훑지 않는다(씬 오브젝트 수 × 셀 수).
                    // 레이어 이름은 길이를 앞에 붙여 잇는다. 가름 글자로 이으면 그 글자가 든 이름의 집합이 다른 집합과 같은 키가 되어 한 셀로 합쳐진다.
                    StringBuilder<constant::buffer::kMax256> cellKeyBuilder;
                    cellKeyBuilder.appendFormat( "%#,%#", static_cast<int64>( record._cell._z ), static_cast<int64>( record._cell._x ) );
                    for ( const string& layer : gameObjectNode._dataLayerList )
                    {
                        cellKeyBuilder.append( '|' ).append( static_cast<uint64>( layer.size() ) ).append( ':' ).append( layer );
                    }
                    const string cellKey   = cellKeyBuilder.toString();
                    const auto   found     = cellIndexMap.find( cellKey );
                    size_t       cellIndex = 0;
                    if ( found == cellIndexMap.end() )
                    {
                        cellIndex = cells.size();
                        cellIndexMap.emplace( cellKey, cellIndex );
                        cells.push_back( SceneDocument::StreamingCell{ record._cell, {}, gameObjectNode._dataLayerList } );
                    }
                    else
                    {
                        cellIndex = found->second;
                    }
                    cells[cellIndex]._contentBounds.include( record._bounds );
                    cells[cellIndex]._gameObjectNodes.push_back( std::move( gameObjectNode ) );
                }
                VectorUtil::sort( cells, []( const SceneDocument::StreamingCell& lhs, const SceneDocument::StreamingCell& rhs )
                {
                    if ( lhs._cell._z != rhs._cell._z )
                        return lhs._cell._z < rhs._cell._z;
                    if ( lhs._cell._x != rhs._cell._x )
                        return lhs._cell._x < rhs._cell._x;
                    return lhs._dataLayerList.size() != rhs._dataLayerList.size() ? lhs._dataLayerList.size() < rhs._dataLayerList.size() : lhs._dataLayerList < rhs._dataLayerList;
                } );
                inoutDoc._gameObjectNodes = std::move( bases );
                inoutDoc._streamingCells  = std::move( cells );
            }

            /** @brief HLOD 대리가 읽고 쓰는 형식입니다 — 씬(5)은 메시(6)를 몰라 타입 표에서 이름으로 찾는다(`packStaticMeshes` 와 같은 규칙). */
            struct HLODMeshTypes
            {
                static constexpr uint32 kMesh     = 0;
                static constexpr uint32 kMaterial = 1;
                static constexpr uint32 kSection  = 2;
                static constexpr uint32 kStatic   = 3; ///< 인스턴스 메시에는 없다(늘 정적이다)
                static constexpr uint32 kVisible  = 4; ///< 인스턴스 메시에는 없다(늘 보인다)
                static constexpr uint32 kKeyCount = 5;

                /** @brief 대리가 읽는 컴포넌트 형식 하나와 그 칸(메시 · 머티리얼 · 구간 · 정적 · 보임 · 패스와 레이어)입니다. */
                struct Source
                {
                    const TypeInfo*     _pType{ nullptr };
                    const PropertyInfo* _props[kKeyCount]{};
                    const PropertyInfo* _pRenderFlagsProp{ nullptr }; ///< `PrimitiveRenderFlags` 칸(형식은 찾을 때 맞췄다)
                };
                static constexpr uint32 kSourceCount     = 2;
                static constexpr uint32 kInstancedSource = 1; ///< `_sources` 에서 인스턴스 메시 자리

                Source              _sources[kSourceCount];       ///< 정적 메시 · 인스턴스 메시(씬 인스턴스를 묶은 것까지 — 언리얼 HLOD 도 ISM 을 넣는다)
                const PropertyInfo* _pMergedPartsProp{ nullptr }; ///< 인스턴스 메시의 합칠 부품 칸 — 부품을 가진 것은 이미 합친 대리라 다시 넣지 않는다
                hashed_string       _vectorTypeName;              ///< 인스턴스 자리 글의 형식(메시 `_localPosition` 의 float3)
            };

            /**
             * @brief 대리 형식을 타입 표에서 찾습니다. 나누기 전에 불러 실패하면 문서를 건드리지 않는다.
             * @return 형식 · 칸이 표에 없으면 오류를 남기고 false 입니다(조용히 대리 없이 넘어가지 않는다).
             */
            [[nodiscard]] static bool tryResolveHLODMeshTypes( const SceneEngineSubsystems& services, string_view scenePath, HLODMeshTypes& outTypes )
            {
                const TypeInfo* const pMeshType      = services._pTypeRegistry != nullptr ? services._pTypeRegistry->findType( hashed_string( SceneMeshTypeNames::kMesh ) ) : nullptr;
                const TypeInfo* const pInstancedType = services._pTypeRegistry != nullptr ? services._pTypeRegistry->findType( hashed_string( SceneMeshTypeNames::kInstancedMesh ) ) : nullptr;
                if ( pMeshType == nullptr || pInstancedType == nullptr )
                {
                    SW_LOG_ERROR_ID( "SceneCellSplitter.HLODTypesMissing", "Scene cook: '%#' streams but '%#' or '%#' is not in the type table - its HLOD proxies cannot be built", scenePath, SceneMeshTypeNames::kMesh,
                                     SceneMeshTypeNames::kInstancedMesh );
                    return false;
                }
                static constexpr const utf8* kMeshKeys[HLODMeshTypes::kKeyCount]      = { SceneMeshKeys::kMeshID, SceneMeshKeys::kMaterialPath, SceneMeshKeys::kSectionName, SceneMeshKeys::kStatic, SceneMeshKeys::kVisible };
                bool                         bPropertiesKnown                         = true;
                const TypeInfo* const        sourceTypes[HLODMeshTypes::kSourceCount] = { pMeshType, pInstancedType }; // 인스턴스 메시가 `kInstancedSource` 자리다
                for ( uint32 sourceIndex = 0; sourceIndex < HLODMeshTypes::kSourceCount; ++sourceIndex )
                {
                    HLODMeshTypes::Source& source = outTypes._sources[sourceIndex];
                    source._pType                 = sourceTypes[sourceIndex];
                    const uint32 keyCount         = source._pType == pMeshType ? HLODMeshTypes::kKeyCount : HLODMeshTypes::kStatic;
                    for ( uint32 keyIndex = 0; keyIndex < keyCount; ++keyIndex )
                    {
                        source._props[keyIndex] = source._pType->findProperty( hashed_string( kMeshKeys[keyIndex] ) );
                        bPropertiesKnown        = bPropertiesKnown && source._props[keyIndex] != nullptr;
                    }
                    // 패스 · 레이어 값은 형식으로 읽어 묶음 키에 넣는다. 빠뜨리면 그림자를 끈 메시가 대리에서 그림자를 드리운다.
                    source._pRenderFlagsProp = source._pType->findProperty( hashed_string( SceneMeshKeys::kRenderFlags ) );
                    bPropertiesKnown         = bPropertiesKnown && source._pRenderFlagsProp != nullptr && PrimitiveRenderFlags::StaticType() != nullptr &&
                                               services._pTypeRegistry->findType( source._pRenderFlagsProp->_typeName ) == PrimitiveRenderFlags::StaticType();
                }
                const PropertyInfo* pPositionProp = pMeshType->findProperty( hashed_string( SceneMeshKeys::kLocalPosition ) );
                outTypes._pMergedPartsProp        = pInstancedType->findProperty( hashed_string( SceneMeshKeys::kPartList ) );
                const bool bPartsKnown            = outTypes._pMergedPartsProp != nullptr && outTypes._pMergedPartsProp->findFlatSequence() != nullptr;
                const bool bPlacementKnown        = bPropertiesKnown && pPositionProp != nullptr;
                if ( bPlacementKnown == false || bPartsKnown == false )
                {
                    SW_LOG_ERROR_ID( "SceneCellSplitter.HLODPropertiesMissing", "Scene cook: '%#' streams but '%#' or '%#' lacks a property the HLOD builder reads", scenePath, SceneMeshTypeNames::kMesh, SceneMeshTypeNames::kInstancedMesh );
                    return false;
                }
                outTypes._vectorTypeName = pPositionProp->_typeName;
                return true;
            }

            /** @brief HLOD 대리 하나에 모을 (메시, 머티리얼, 구간, 패스와 레이어) 묶음입니다 — 인스턴스마다 월드 위치 · 회전 · 스케일 글 셋. */
            struct HLODGroup
            {
                string               _meshText;
                string               _materialText;
                string               _sectionText;
                PrimitiveRenderFlags _renderFlags;
                vector<string>       _transformTexts;
                vector<float3>       _positionList; ///< 인스턴스마다 월드 위치(합칠 때 중심을 뺀다)
            };

            /** @brief 조각 하나의 묶음 목록과, 메시 글로 묶음을 찾는 색인입니다(오브젝트마다 묶음 목록을 훑지 않는다). 색인은 목록에서 파생되므로 `getOrCreateGroup` 한 곳에서만 채운다. */
            struct HLODGroupSet
            {
                vector<HLODGroup>                     _groupList;
                unordered_map<string, vector<size_t>> _meshGroupIndexMap; ///< 메시 글 → 그 메시의 묶음 자리(머티리얼 · 구간 · 패스가 다른 묶음 몇 개)

                void clear()
                {
                    _groupList.clear();
                    _meshGroupIndexMap.clear();
                }
                /** @brief 메시 · 머티리얼 · 구간 · 패스와 레이어가 모두 같은 묶음을 찾고, 없으면 만듭니다. */
                HLODGroup& getOrCreateGroup( const string& meshText, const string& materialText, const string& sectionText, const PrimitiveRenderFlags& renderFlags )
                {
                    vector<size_t>& indices = _meshGroupIndexMap[meshText];
                    for ( const size_t index : indices )
                    {
                        HLODGroup& group         = _groupList[index];
                        const bool bSameMaterial = group._materialText == materialText && group._sectionText == sectionText;
                        if ( bSameMaterial && group._renderFlags == renderFlags )
                            return group;
                    }
                    indices.push_back( _groupList.size() );
                    return _groupList.emplace_back( HLODGroup{ meshText, materialText, sectionText, renderFlags, {}, {} } );
                }
            };

            /**
             * @brief 오브젝트 @p pObject 와 그 부품(`forEachPartObject`)의 정적 메시 · 인스턴스 메시를 @p inoutGroupSet 에 모읍니다.
             * @details 자리는 월드 행렬을 나눠 쓴다 — 대리는 원점에 있다. 규칙 식생(`FoliageComponent`) · 흩뿌린 소품은 실행 때 짓고 제 페이드 거리에서 사라지므로 넣지 않는다
             *          (언리얼도 런타임 생성 PCG · 랜드스케이프 잔디는 HLOD 에 없다).
             */
            static void collectHLODMeshes( const GameObject* pObject, const unordered_set<const GameObject*>& gameObjectSet, const HLODMeshTypes& types,
                                           HLODGroupSet& inoutGroupSet )
            {
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
                (void)forEachPartObject( pObject, gameObjectSet, [&context, &types, &inoutGroupSet]( const GameObject* pPart )
                {
                    for ( const Component* pComponent : pPart->getComponents() )
                    {
                        // 형식이 정확히 같은 것만 — 스킨 · 스프라이트(파생)는 대리가 대신 그릴 수 없다. 부품을 가진 인스턴스 메시는 이미 합친 대리다.
                        const HLODMeshTypes::Source* pSource = nullptr;
                        for ( const HLODMeshTypes::Source& source : types._sources )
                        {
                            pSource = pComponent != nullptr && pComponent->getTypeInfo() == source._pType ? &source : pSource;
                        }
                        if ( pSource == nullptr || pComponent->isSceneComponent() == false )
                            continue;
                        const PropertyInfo& partsProp = *types._pMergedPartsProp;
                        if ( pSource == &types._sources[HLODMeshTypes::kInstancedSource] && partsProp.findFlatSequence()->getSize( partsProp.getRawPointer( pComponent ) ) != 0 )
                            continue;
                        // 움직이는 메시(정적이 아님)와 숨긴 메시는 대리에 넣지 않는다.
                        string texts[HLODMeshTypes::kKeyCount] = { string{}, string{}, string{}, string{ "true" }, string{ "true" } };
                        for ( uint32 keyIndex = 0; keyIndex < HLODMeshTypes::kKeyCount; ++keyIndex )
                        {
                            if ( pSource->_props[keyIndex] != nullptr )
                                texts[keyIndex] = PropertySerializer::formatPropertyText( *pSource->_props[keyIndex], ObjectAddress{ pComponent }, context );
                        }
                        if ( texts[HLODMeshTypes::kStatic] != "true" || texts[HLODMeshTypes::kVisible] != "true" )
                            continue;
                        const PrimitiveRenderFlags& renderFlags = *static_cast<const PrimitiveRenderFlags*>( pSource->_pRenderFlagsProp->getRawPointer( pComponent ) );
                        HLODGroup*                  pGroup      = nullptr; // 그릴 것이 있는 첫 변환에서 만든다(없는 묶음을 남기지 않는다)
                        vector<float4x4>            worlds;
                        static_cast<const SceneComponent*>( pComponent )->collectDrawnTransforms( worlds );
                        for ( const float4x4& world : worlds )
                        {
                            float3     scale{};
                            quaternion rotation{};
                            float3     position{};
                            if ( world.decomposeLossy( scale, rotation, position ) == false )
                                continue; // 스케일 0 — 그릴 것이 없다
                            const float3 euler = rotation.getEulerAngles();
                            if ( pGroup == nullptr )
                                pGroup = &inoutGroupSet.getOrCreateGroup( texts[HLODMeshTypes::kMesh], texts[HLODMeshTypes::kMaterial], texts[HLODMeshTypes::kSection], renderFlags );
                            pGroup->_positionList.push_back( position );
                            pGroup->_transformTexts.push_back( ValueSerializer::formatValueText( ValueAddress{ &position }, types._vectorTypeName, context ) );
                            pGroup->_transformTexts.push_back( ValueSerializer::formatValueText( ValueAddress{ &euler }, types._vectorTypeName, context ) );
                            pGroup->_transformTexts.push_back( ValueSerializer::formatValueText( ValueAddress{ &scale }, types._vectorTypeName, context ) );
                        }
                    }
                    return true;
                } );
            }

            /**
             * @brief 한 조각에 @p maxInstanceCount 이하로 놓인 묶음을 머티리얼마다 부품(`_parts`)을 가진 인스턴스 메시 하나로 씁니다(@p appendComponent 가 컴포넌트 노드를 만든다).
             * @details 머티리얼 하나에 합칠 자리가 하나뿐이면 합치지 않는다 — 인스턴스로 그려도 그리기 하나다.
             * @return 묶음마다 합쳤으면 1 입니다.
             */
            template <typename AppendComponent>
            [[nodiscard]] static vector<uint8> appendMergedGroups( const vector<HLODGroup>& groups, const uint32 maxInstanceCount, const HLODMeshTypes& types, const AppendComponent& appendComponent )
            {
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
                vector<uint8>           mergedList( groups.size(), 0 );
                // 같은 머티리얼 · 같은 패스와 레이어의 합칠 수 있는 묶음을 한 번 훑어 상자에 모은다(상자는 첫 묶음 차례 — 결정적). 합친 메시 하나는 값 하나로 그린다.
                struct MergeBucket
                {
                    size_t         _firstIndex{ 0 };
                    vector<size_t> _members;
                    float3         _sum{};
                    uint32         _partCount{ 0 };
                };
                vector<MergeBucket>                        buckets;
                unordered_map<string_view, vector<size_t>> materialBucketMap; // 머티리얼 글 → 상자 자리(패스와 레이어가 다른 상자는 같은 머티리얼에 몇 개뿐이다)
                for ( size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex )
                {
                    const HLODGroup& group = groups[groupIndex];
                    if ( group._positionList.size() > maxInstanceCount )
                        continue;
                    vector<size_t>&     candidates   = materialBucketMap[string_view( group._materialText )];
                    MergeBucket*        pBucket      = nullptr;
                    const size_t* const pBucketIndex = VectorUtil::findIf( candidates, [&]( const size_t bucketIndex )
                    { return groups[buckets[bucketIndex]._firstIndex]._renderFlags == group._renderFlags; } );
                    if ( pBucketIndex != nullptr )
                        pBucket = &buckets[*pBucketIndex];
                    if ( pBucket == nullptr )
                    {
                        candidates.push_back( buckets.size() );
                        buckets.push_back( MergeBucket{} );
                        pBucket              = &buckets.back();
                        pBucket->_firstIndex = groupIndex;
                    }
                    pBucket->_members.push_back( groupIndex );
                    for ( const float3& position : group._positionList )
                    {
                        pBucket->_sum = pBucket->_sum + position;
                        ++pBucket->_partCount;
                    }
                }
                for ( const MergeBucket& bucket : buckets )
                {
                    const size_t firstIndex = bucket._firstIndex;
                    if ( bucket._partCount < 2 )
                        continue;
                    const float3          center    = bucket._sum * ( 1.0f / static_cast<float32>( bucket._partCount ) );
                    const vector<size_t>& members   = bucket._members;
                    XMLNode               component = appendComponent( SceneMeshTypeNames::kInstancedMesh );
                    component.setAttribute( SceneMeshKeys::kMaterialPath, string_view( groups[firstIndex]._materialText ) );
                    SceneCellSplitter::appendRenderFlags( component, groups[firstIndex]._renderFlags );
                    const XMLNode instance = component.appendChild( SceneMeshKeys::kInstanceList ).appendChild( SceneMeshTypeNames::kInstanceTransform );
                    instance.setAttribute( SceneMeshKeys::kPosition, string_view( ValueSerializer::formatValueText( ValueAddress{ &center }, types._vectorTypeName, context ) ) );
                    const XMLNode parts = component.appendChild( SceneMeshKeys::kPartList );
                    for ( const size_t groupIndex : members )
                    {
                        const HLODGroup& group = groups[groupIndex];
                        mergedList[groupIndex] = 1;
                        for ( size_t instanceIndex = 0; instanceIndex < group._positionList.size(); ++instanceIndex )
                        {
                            const float3  relative = group._positionList[instanceIndex] - center;
                            const XMLNode part     = parts.appendChild( SceneMeshTypeNames::kHLODMeshPart );
                            part.setAttribute( SceneMeshKeys::kMeshID, string_view( group._meshText ) );
                            part.setAttribute( SceneMeshKeys::kSectionName, string_view( group._sectionText ) );
                            part.setAttribute( SceneMeshKeys::kPosition, string_view( ValueSerializer::formatValueText( ValueAddress{ &relative }, types._vectorTypeName, context ) ) );
                            part.setAttribute( SceneMeshKeys::kRotation, string_view( group._transformTexts[instanceIndex * 3 + 1] ) );
                            part.setAttribute( SceneMeshKeys::kScale, string_view( group._transformTexts[instanceIndex * 3 + 2] ) );
                        }
                    }
                }
                return mergedList;
            }

            /**
             * @brief 셀 조각마다 정적 메시를 인스턴스 메시로 모은 HLOD 대리 씬 오브젝트를 기본 목록(늘 올라 있음)에 더하고 조각에 그 파일 id 를 적습니다(설계 "씬 스트리밍 (라)").
             * @details 언리얼 World Partition HLOD 레이어 둘과 같은 꼴이다 — 한 조각에 `_hlodMergeMaxInstanceCount` 보다 많이 놓인 메시는 원본 메시를 인스턴스로(Instancing), 그 이하로 놓인 메시는
             *          머티리얼마다 메시 하나로 합친다(MeshMerge, 부품을 가진 `InstancedMeshComponent`). 대리는 원점의 씬 컴포넌트 아래 (메시, 머티리얼, 구간)마다 `InstancedMeshComponent` 하나 ·
             *          머티리얼마다 합친 것 하나이고 자리는 월드 자리다(합치는 것은 부품들의 중심에 둔다 — 정점이 중심 둘레라 경계 구가 작다). 조각의 레이어를 물려받아 레이어가 꺼지면 대리도 없다.
             *          정적 메시가 없는 조각은 대리가 없다. @p objectByFileID 는 나누기 전에 지은 배치 씬의 오브젝트다.
             */
            static void createHLODProxies( const HLODMeshTypes& types, const unordered_map<uint64, GameObject*>& objectByFileID, SceneDocument& inoutDoc, string_view scenePath )
            {
                unordered_set<const GameObject*> gameObjectSet;
                for ( const auto& [fileID, pObject] : objectByFileID )
                {
                    gameObjectSet.insert( pObject );
                }
                uint64 nextFileID = SceneDocument::computeMaxFileID( inoutDoc._gameObjectNodes );
                for ( const SceneDocument::StreamingCell& cell : inoutDoc._streamingCells )
                {
                    nextFileID = MathUtil::max( nextFileID, SceneDocument::computeMaxFileID( cell._gameObjectNodes ) );
                }
                nextFileID += 1;

                uint32       proxyCount = 0;
                HLODGroupSet groupSet;
                for ( SceneDocument::StreamingCell& cell : inoutDoc._streamingCells )
                {
                    groupSet.clear();
                    for ( const SceneDocument::GameObjectNode& node : cell._gameObjectNodes )
                    {
                        const auto objectIt = objectByFileID.find( node._fileID );
                        if ( objectIt != objectByFileID.end() )
                            collectHLODMeshes( objectIt->second, gameObjectSet, types, groupSet );
                    }
                    const vector<HLODGroup>& groups = groupSet._groupList;
                    if ( groups.empty() )
                        continue;

                    SceneDocument::GameObjectNode            proxy{};
                    StringBuilder<constant::buffer::kMax256> proxyName;
                    proxyName.appendFormat( "HLOD_%#_%#", static_cast<int64>( cell._cell._x ), static_cast<int64>( cell._cell._z ) );
                    for ( const string& layer : cell._dataLayerList )
                    {
                        proxyName.append( '_' ).append( layer );
                    }
                    proxy._name          = proxyName.toString();
                    proxy._fileID        = nextFileID++;
                    proxy._dataLayerList = cell._dataLayerList;

                    XMLDocument state;
                    XMLNode     root = state.appendRoot( "GameObject" );
                    root.setAttribute( kSchemaVersionKey, kObjectReflectedSchemaVersion );
                    root.setAttribute( GameObject::kNameKey, string_view( proxy._name ) );
                    root.setAttribute( GameObject::kActiveKey, "true" );
                    root.setAttribute( GameObject::kAlwaysLoadedKey, "true" ); // 셀에 들지 않는다 — 원점 자리라 런타임 스폰으로 셀에 넣지 않게(`SceneStreamingSubsystem::regroupObjects`)
                    // 지역 id 를 적는다 — 루트 씬 컴포넌트는 1, 묶음 컴포넌트는 2 부터. 부착은 루트의 id 키다(`ComponentStableKey`).
                    constexpr uint32 kRootLocalID  = 1;
                    uint32           nextLocalID   = kRootLocalID + 1;
                    const string     rootKey       = ComponentStableKey::formatKey( kRootLocalID );
                    XMLNode          components    = root.appendChild( GameObject::kComponentListKey );
                    XMLNode          rootComponent = components.appendChild( "SceneComponent" );
                    rootComponent.setAttribute( Component::kLocalIDKey, kRootLocalID );
                    const auto appendComponent = [&components, &nextLocalID, &rootKey]( const utf8* pTypeName )
                    {
                        XMLNode component = components.appendChild( pTypeName );
                        component.setAttribute( Component::kLocalIDKey, nextLocalID++ );
                        component.setAttribute( SceneComponent::kAttachOwnerKey, "None" );
                        component.setAttribute( SceneComponent::kAttachComponentKey, string_view( rootKey ) );
                        return component;
                    };
                    const vector<uint8> mergedList = appendMergedGroups( groups, inoutDoc._sceneSettings._hlodMergeMaxInstanceCount, types, appendComponent );
                    for ( size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex )
                    {
                        if ( mergedList[groupIndex] != 0 )
                            continue;
                        const HLODGroup& group     = groups[groupIndex];
                        XMLNode          component = appendComponent( SceneMeshTypeNames::kInstancedMesh );
                        component.setAttribute( SceneMeshKeys::kMeshID, string_view( group._meshText ) );
                        component.setAttribute( SceneMeshKeys::kMaterialPath, string_view( group._materialText ) );
                        component.setAttribute( SceneMeshKeys::kSectionName, string_view( group._sectionText ) );
                        SceneCellSplitter::appendRenderFlags( component, group._renderFlags );
                        const XMLNode instances = component.appendChild( SceneMeshKeys::kInstanceList );
                        for ( size_t textIndex = 0; textIndex + 2 < group._transformTexts.size(); textIndex += 3 )
                        {
                            const XMLNode instance = instances.appendChild( SceneMeshTypeNames::kInstanceTransform );
                            instance.setAttribute( SceneMeshKeys::kPosition, string_view( group._transformTexts[textIndex] ) );
                            instance.setAttribute( SceneMeshKeys::kRotation, string_view( group._transformTexts[textIndex + 1] ) );
                            instance.setAttribute( SceneMeshKeys::kScale, string_view( group._transformTexts[textIndex + 2] ) );
                        }
                    }
                    proxy._embeddedXML = root.toString();
                    cell._hlodFileID   = proxy._fileID;
                    inoutDoc._gameObjectNodes.push_back( std::move( proxy ) );
                    ++proxyCount;
                }
                if ( proxyCount > 0 )
                {
                    SW_LOG_INFO_ID( "SceneCellSplitter.SceneCookHLODProxies", "Scene cook: '%#' built %# HLOD proxies for %# cells", scenePath, proxyCount,
                                    static_cast<uint32>( inoutDoc._streamingCells.size() ) );
                }
            }

            /**
             * @brief 스트리밍하는 씬의 씬 오브젝트를 셀로 나눕니다. 늘 올라 있는 씬 오브젝트는 `_gameObjectNodes` 에 남고 나머지는 `_streamingCells` 로 갑니다.
             * @details 쿠킹된 문서를 한 번 더 지어 오브젝트마다 자리 · 플래그 · 참조를 읽는다. 셀을 넘는 참조(`StreamingCellGrid::findCrossCellReferences`)나
             *          프리팹을 찾지 못한 씬 오브젝트가 있으면 오류를 남기고 false 다 — 런타임에 조용히 끊기는 참조 · 빠지는 씬 오브젝트를 쿠킹본에 싣지 않는다.
             */
            static bool partitionStreamingCells( const SceneEngineSubsystems& services, SceneDocument& inoutDoc, string_view scenePath,
                                                 vector<StreamingCellReference>* pOutViolations )
            {
                StreamingCellGrid grid;
                if ( StreamingCellGrid::tryCreate( inoutDoc._sceneSettings._cellGrid, grid ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCellSplitter.SceneCookStreamsBut", "Scene cook: '%#' streams but its cell grid is not usable", scenePath );
                    return false;
                }

                Scene      placement{ "SceneCellSplitter.Placement", services };
                const bool bBuilt = placement.instantiateAllDataLayers( inoutDoc );
                if ( bBuilt == false || placement.getUnresolvedGameObjectCount() > 0 )
                {
                    SW_LOG_ERROR_ID( "SceneCellSplitter.SceneCookCouldNot", "Scene cook: '%#' could not be built to place its entities in cells (%# entities without a prefab)", scenePath,
                                     static_cast<uint32>( placement.getUnresolvedGameObjectCount() ) );
                    return false;
                }
                unordered_map<uint64, GameObject*> objectByFileID;
                placement.collectObjectsByFileID( objectByFileID );
                ObjectSavedIDMap savedIDMap;
                placement.collectSavedIDMap( savedIDMap );

                if ( placement.getObjectManager()->hasDirtySceneTransforms() )
                    placement.getObjectManager()->flushSceneTransforms(); // 경계 · HLOD 가 월드 행렬을 읽는다
                vector<StreamingCellObjectRecord> records;
                vector<StreamingCellReference>    references;
                if ( collectCellRecords( inoutDoc, grid, objectByFileID, savedIDMap, scenePath, records, references ) == false )
                    return false;

                vector<StreamingCellReference> violations;
                StreamingCellGrid::findCrossCellReferences( records, references, violations );
                if ( violations.empty() == false )
                {
                    reportCrossCellViolations( violations, objectByFileID, scenePath );
                    if ( pOutViolations != nullptr )
                        *pOutViolations = std::move( violations );
                    return false;
                }

                HLODMeshTypes hlodTypes{};
                if ( tryResolveHLODMeshTypes( services, scenePath, hlodTypes ) == false )
                    return false;
                splitIntoCells( inoutDoc, records );
                // 나눈 조각마다 HLOD 대리를 굽는다 — 배치 씬(`placement`)이 아직 살아 있어 씬 오브젝트의 월드 자리를 그대로 읽는다.
                createHLODProxies( hlodTypes, objectByFileID, inoutDoc, scenePath );
                SW_LOG_INFO_ID( "SceneCellSplitter.SceneCookSplitCells", "Scene cook: '%#' split into %# cells (%# entities always loaded)", scenePath, static_cast<uint32>( inoutDoc._streamingCells.size() ),
                                static_cast<uint32>( inoutDoc._gameObjectNodes.size() ) );
                return true;
            }
        };
    } // namespace

    bool SceneCellSplitter::split( const SceneEngineSubsystems& services, SceneDocument& inoutDoc, string_view sceneName,
                                   vector<StreamingCellReference>* pOutViolations )
    {
        if ( pOutViolations != nullptr )
            pOutViolations->clear();
        if ( inoutDoc._sceneSettings._bStreaming == false )
            return true;
        if ( inoutDoc._streamingCells.empty() == false )
        {
            SW_LOG_ERROR_ID( "SceneCellSplitter.SceneCookAlreadySplit", "Scene cook: '%#' is already split into cells", sceneName );
            return false;
        }
        return SceneCellSplitterInternal::partitionStreamingCells( services, inoutDoc, sceneName, pOutViolations );
    }

    void SceneCellSplitter::appendRenderFlags( const XMLNode& component, const PrimitiveRenderFlags& renderFlags )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        const XMLNode           node    = component.appendChild( SceneMeshKeys::kRenderFlags );
        for ( const PropertyInfo& flagProp : PrimitiveRenderFlags::StaticType()->getProperties() )
        {
            node.setAttribute( flagProp._name.c_str(), string_view( PropertySerializer::formatPropertyText( flagProp, ObjectAddress{ &renderFlags }, context ) ) );
        }
    }

    bool StreamingCellPreview::rebuild( Scene& scene, StreamingCellPreview& outPreview )
    {
        outPreview = StreamingCellPreview{};
        if ( scene.getSceneSettings()._bStreaming == false )
        {
            SW_LOG_ERROR_ID( "SceneCellSplitter.StreamingCellPreviewDoes", "Streaming cell preview: '%#' does not stream", scene.getName().c_str() );
            return false;
        }
        SceneDocument doc{};
        if ( scene.serializeToDocument( doc ) == false )
        {
            SW_LOG_ERROR_ID( "SceneCellSplitter.StreamingCellPreviewCould", "Streaming cell preview: '%#' could not be written as a document", scene.getName().c_str() );
            return false;
        }
        // 문서의 파일 id 는 씬이 들고 있는 표(런타임 id → 파일 id)에서 왔다 — 뒤집어 열린 씬의 오브젝트로 되돌린다.
        ObjectSavedIDMap savedIDMap;
        scene.collectSavedIDMap( savedIDMap );
        unordered_map<uint64, uint64> objectIDByFileID;
        objectIDByFileID.reserve( savedIDMap.size() );
        for ( const auto& [objectID, fileID] : savedIDMap )
        {
            objectIDByFileID.emplace( fileID, objectID );
        }
        const auto toObjectID = [&objectIDByFileID]( uint64 fileID )
        {
            const auto objectIt = objectIDByFileID.find( fileID );
            return objectIt != objectIDByFileID.end() ? objectIt->second : uint64{ 0 };
        };

        vector<StreamingCellReference> violations;
        if ( SceneCellSplitter::split( scene.getSceneEngineSubsystems(), doc, scene.getName(), &violations ) == false )
        {
            if ( violations.empty() )
                return false; // 나누지 못한 이유는 쿠커가 로그에 남겼다
            for ( const StreamingCellReference& violation : violations )
            {
                outPreview._violations.push_back( StreamingCellReference{ toObjectID( violation._fromObjectID ), toObjectID( violation._toObjectID ) } );
            }
            return true;
        }
        for ( const SceneDocument::GameObjectNode& gameObjectNode : doc._gameObjectNodes )
        {
            // 쿠커가 만든 씬 오브젝트(HLOD 대리, 조각의 `_hlodFileID`)는 열린 씬에 없으므로 뺀다.
            const uint64 objectID = toObjectID( gameObjectNode._fileID );
            if ( objectID != 0 )
                outPreview._alwaysLoadedIDs.push_back( objectID );
        }
        for ( const SceneDocument::StreamingCell& cell : doc._streamingCells )
        {
            StreamingCellPreviewCell& previewCell = outPreview._cellList.emplace_back();
            previewCell._cell                     = cell._cell;
            for ( const SceneDocument::GameObjectNode& gameObjectNode : cell._gameObjectNodes )
            {
                previewCell._objectIDs.push_back( toObjectID( gameObjectNode._fileID ) );
            }
        }
        return true;
    }
} // namespace sw
