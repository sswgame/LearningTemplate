#include "pch.h"

#include "Engine/World/Scene/SceneDocument.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/ScopedAssetLoad.h"
#include "Engine/Data/Content/AssetCookPath.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetFieldWrite.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 씬 루트(`<Scene formatVersion name>`)의 칸입니다. 이름을 적지 않으면 파일 이름이다. `formatVersion` 은 에셋 형식이 읽는다. */
    REFLECT()
    struct SceneRootParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
    };

    namespace
    {
        struct SceneDocumentInternal
        {
            static constexpr const utf8* kRoot              = "Scene";
            static constexpr const utf8* kGameObjectNodes   = "gameObjects";
            static constexpr const utf8* kNode              = "node";
            static constexpr const utf8* kGameObject        = "GameObject";
            static constexpr const utf8* kDefaultGameObject = "Entity";

            static constexpr const utf8* kArrGameObjectNodesChild[] = { kNode };

            // 배치: 이름 · 월드 설정(리플렉션 바이너리) · 기본 씬 오브젝트 목록 · 셀 목록(셀 좌표 x · z, 그 셀의 씬 오브젝트 목록).
            // 씬 오브젝트 하나: 이름 · 프리팹 경로 · XML 상태 · 바이너리 상태 · 파일 id · 덮어쓴 것(`_prefabOverrideXML`) · id 범위 · 앵커 파일 id · 레이어 목록 · 인스턴스 덮어쓰기 목록.
            // 프리팹은 경로 하나로 가리킨다. 상태의 컴포넌트 키는 고정 지역 id(`_localID`, `ComponentStableKey` — 감사 A-2)다. 셀에는 레이어 목록이 붙는다.
            // 셀 목록은 색인(좌표 · 레이어 · 내용 구간)이고 셀 내용(씬 오브젝트 목록)은 색인 뒤에 셀마다 이어 붙는다 — 씬을 열 때 색인만 풀고 내용은 셀을 올릴 때 구간으로 읽는다(감사 A-13).
            // 매직 · 판 뒤에 머리 길이(이 고정 머리 포함) · 내용 길이가 온다 — 로더는 고정 머리와 머리만 구간으로 읽고 셀 내용은 읽지 않는다.
            // 구간의 시작은 머리 끝에서 센 값으로 적는다(머리 길이가 레이어 이름에 달려 쓰기 전에 절대 위치를 모른다).
            // 셀 색인 뒤에 셀 씬 오브젝트의 가장 큰 파일 id(`_maxCellFileID`)가 온다 — 색인만 읽은 씬이 새 파일 id 를 내려간 셀과 겹치지 않게 고른다.
            // 쿠킹본은 쿠커가 매번 다시 쿠킹하는 산출물이라 이 판만 읽는다 — 배치를 바꾸면 판을 올린다.
            // 셀 색인의 구간 뒤에 그 조각의 HLOD 대리 파일 id(`StreamingCell::_hlodFileID`, 0 이면 없음)가 온다.
            // 그 뒤에 조각 내용의 XZ 경계(`StreamingCell::_contentBounds`, 최소 x · z · 최대 x · z — 빈 경계면 최소가 최대보다 크다)가 온다.
            // 그 뒤에 조각 씬 오브젝트의 파일 id 목록(`StreamingCell::_listFileID`, 수 · id 마다 8바이트)이 온다.
            // 바이너리 상태의 컴포넌트 핸들은 키 해시 뒤에 지역 id 를 싣는다(판 2, `ObjectStateSerializer`).
            // 판은 `SceneDocument::kBinFormat` 이다(쿠킹 키가 판을 읽는다).
            // 고정 머리: 매직 · 판 · 머리 길이 · 내용 길이.
            static constexpr uint64 kFixedHeadBytes = 2u * sizeof( uint32 ) + 2u * sizeof( uint64 );
            // 씬 오브젝트 하나는 길이 앞머리(4바이트)를 쓰는 필드 다섯, 목록 수 둘, 파일 id · id 범위 · 앵커 id(8바이트씩)다 — 파일이 말한 개수를 그대로 잡지 않는 데 쓴다.
            static constexpr uint32 kMinBytesPerGameObject = 7u * sizeof( uint32 ) + 3u * sizeof( uint64 );
            // 셀 색인 한 줄은 좌표 둘 · 레이어 수 · 내용 구간(시작 · 길이) · HLOD 대리 id · 경계 넷 · 파일 id 수다.
            static constexpr uint32 kMinBytesPerCell = 2u * sizeof( int32 ) + 2u * sizeof( uint32 ) + 3u * sizeof( uint64 ) + 4u * sizeof( float32 );
            /** @brief 인스턴스 멤버의 이름에서 앵커 이름과 내부 이름을 가르는 글자입니다. 네트워크 씬 번호가 이름의 해시라(`NetObjectTableSubsystem`) 멤버 이름은 인스턴스마다 달라야 한다. */
            static constexpr const utf8* kInstanceNameSeparator = "/";

            /** @brief 씬 파일의 상속 규칙입니다. 씬 오브젝트는 파일 id 가 열쇠이고, `<GameObject>` · `<PrefabOverrides>` 는 자식이 적으면 통째로 바뀐다(컴포넌트 목록의 열쇠가 칸 값이 아니다 — `DataInheritance.md`). */
            static DataInheritanceSchema makeInheritanceSchema()
            {
                DataInheritanceSchema schema{ kRoot };
                schema._listKeptAttribute.emplace_back( AssetXMLFormat::kXMLAttributeName );
                DataInheritanceSchema settings = DataInheritanceSchema::makeFromType( *SceneSettings::StaticType() );
                settings._name                 = SceneSettings::kElementName;
                schema._listChild.push_back( std::move( settings ) );
                schema._listChild.push_back( DataInheritanceSchema::makeKeyedList( kGameObjectNodes, "id" ) );
                return schema;
            }

            /** @brief 글 목록을 씁니다(수, 글마다). */
            static void writeTextList( Archive& arch, const vector<string>& listText )
            {
                arch << static_cast<uint32>( listText.size() );
                for ( const string& text : listText )
                {
                    arch << text;
                }
            }

            /** @brief `writeTextList` 의 짝입니다. 파일이 말한 개수가 남은 바이트에 들어가지 않으면 false 입니다. */
            [[nodiscard]] static bool readTextList( Archive& arch, vector<string>& outListText )
            {
                uint32 count{ 0 };
                count = arch.readCount( sizeof( uint32 ) );
                if ( arch.isError() )
                    return false;
                outListText.resize( count );
                for ( string& text : outListText )
                {
                    arch >> text;
                }
                return arch.isError() == false;
            }

            /** @brief 셀 색인의 파일 id 목록을 읽습니다(수, id 마다 8바이트). 파일이 말한 개수가 남은 바이트에 들어가지 않거나 0 인 id 가 있으면 false 입니다. */
            [[nodiscard]] static bool readFileIDList( Archive& arch, vector<uint64>& outListFileID )
            {
                const uint32 count = arch.readCount( sizeof( uint64 ) );
                if ( arch.isError() )
                    return false;
                outListFileID.resize( count );
                for ( uint64& fileID : outListFileID )
                {
                    arch >> fileID;
                    if ( fileID == 0 )
                        return false;
                }
                return arch.isError() == false;
            }

            /** @brief 레이어 칸(`Winter,Night`)을 정렬한 이름 목록으로 읽습니다. */
            static void parseDataLayers( string_view text, vector<string>& outListLayer )
            {
                outListLayer = StringUtil::splitToStrings( text, ",", StringUtil::kSplitTrimDropEmpty );
                VectorUtil::sortUnique( outListLayer );
            }

            /** @brief 씬 오브젝트가 쓰는 레이어를 씬이 모두 선언했는지 봅니다 — 이름을 잘못 적으면 그 씬 오브젝트가 영영 오르지 않는다. 없으면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool validateDataLayersDeclared( const SceneDocument& doc, string_view absPath )
            {
                for ( const SceneDocument::GameObjectNode& node : doc._listGameObjectNode )
                {
                    const string* pUndeclared = doc._sceneSettings.findUndeclaredDataLayer( node._listDataLayer );
                    if ( pUndeclared == nullptr )
                        continue;
                    SW_LOG_ERROR_ID( "SceneDocument.DataLayerNotDeclared", "Entity '%#' is on data layer '%#' that <%#> does not declare in %# - the scene is not loaded", node._name, *pUndeclared, SceneSettings::kElementName, absPath );
                    return false;
                }
                return true;
            }

            /** @brief 씬 오브젝트 목록을 씁니다(수, 씬 오브젝트마다 필드). */
            static void writeGameObjects( Archive& arch, const vector<SceneDocument::GameObjectNode>& listNode )
            {
                arch << static_cast<uint32>( listNode.size() );
                for ( const SceneDocument::GameObjectNode& gameObjectNode : listNode )
                {
                    arch << gameObjectNode._name;
                    arch << gameObjectNode._prefab;
                    arch << gameObjectNode._embeddedXML;
                    arch << gameObjectNode._embeddedStateBytes;
                    arch << gameObjectNode._fileID;
                    arch << gameObjectNode._prefabOverrideXML;
                    arch << gameObjectNode._idScope;
                    arch << gameObjectNode._instanceAnchorFileID;
                    writeTextList( arch, gameObjectNode._listDataLayer );
                    writeTextList( arch, gameObjectNode._listInstanceOverrideXML );
                }
            }

            /**
             * @brief 씬 오브젝트 목록을 읽습니다(`writeGameObjects` 의 짝). 실패하면 오류를 남기고 false 입니다.
             * @details 파일이 말한 개수를 그대로 잡아 두지 않는다. 남은 바이트를 씬 오브젝트 최소 크기로 나눈 것보다 많은 씬 오브젝트는 있을 수 없다 —
             *          손상된 씬 하나가 수백 기가짜리 `reserve` 가 되는 것을 여기서 막는다.
             */
            [[nodiscard]] static bool readGameObjects( Archive& arch, vector<SceneDocument::GameObjectNode>& outListNode, string_view absPath )
            {
                uint32 gameObjectCount{ 0 };
                gameObjectCount = arch.readCount( kMinBytesPerGameObject );
                if ( arch.isError() )
                {
                    SW_LOG_ERROR_ID( "SceneDocument.BinarySceneClaimsGameObjects", "Binary scene claims more entities than can fit in its %# remaining bytes: %#", arch.getRemainingBytes(), absPath );
                    return false;
                }

                outListNode.reserve( gameObjectCount );
                for ( uint32 gameObjectIndex = 0; gameObjectIndex < gameObjectCount; ++gameObjectIndex )
                {
                    SceneDocument::GameObjectNode node{};
                    arch >> node._name >> node._prefab >> node._embeddedXML >> node._embeddedStateBytes >> node._fileID >> node._prefabOverrideXML >> node._idScope >> node._instanceAnchorFileID;
                    const bool bListsRead = readTextList( arch, node._listDataLayer ) && readTextList( arch, node._listInstanceOverrideXML );
                    // 잘린 파일에서 남은 횟수를 마저 도는 것은 빈 노드를 쌓는 일일 뿐이다.
                    if ( bListsRead == false || arch.isError() )
                    {
                        SW_LOG_ERROR_ID( "SceneDocument.BinarySceneStreamCorrupted", "Binary scene stream corrupted in %#", absPath );
                        return false;
                    }
                    outListNode.push_back( std::move( node ) );
                }
                return true;
            }

            /**
             * @brief 파일 id 가 0 이거나 겹치거나 상한(`kMaxLocalFileID`)을 넘는 씬 오브젝트가 있으면 오류를 남기고 false 입니다. 글 문서(펼친 뒤), 쿠킹 바이너리(머리 · 셀 내용), 세이브 씬 오브젝트 목록이 함께 쓴다.
             * @details 부착 · 오브젝트 참조는 배치 안에서 파일 id 로 풀린다. 겹치면 한쪽만 찾아 엉뚱한 씬 오브젝트에 붙고, 0 은 id 가 없는 것으로 읽혀 참조가 끊긴다.
             *          상한을 넘는 id 를 받으면 씬의 다음 파일 id(가장 큰 id + 1)가 0 으로 감긴다.
             * @param wideFileID 상한을 보지 않는 넓은 id 하나입니다(세이브의 하위 레벨 앵커 — 이름에서 나온 넓은 값이라 멤버처럼 앵커 id 가 없다). 0 이면 없다.
             */
            [[nodiscard]] static bool validateFileIDs( const vector<SceneDocument::GameObjectNode>& listNode, string_view absPath, const uint64 wideFileID = 0 )
            {
                unordered_set<uint64> uniqueFileID;
                uniqueFileID.reserve( listNode.size() );
                for ( const SceneDocument::GameObjectNode& node : listNode )
                {
                    if ( node._fileID == 0 || uniqueFileID.insert( node._fileID ).second == false )
                    {
                        SW_LOG_ERROR_ID( "SceneDocument.InstanceIDCollision", "Entity '%#' in %# has the file id %#, which is zero or already taken - the scene is not loaded", node._name, absPath, node._fileID );
                        return false;
                    }
                    const bool bLocalNode = node._instanceAnchorFileID == 0 && node._fileID != wideFileID;
                    if ( bLocalNode && node._fileID > SceneDocument::kMaxLocalFileID )
                    {
                        SW_LOG_ERROR_ID( "SceneDocument.FileIDTooLarge", "Entity '%#' in %# has the file id %#, above the limit %# - the scene is not loaded", node._name, absPath, node._fileID,
                                         SceneDocument::kMaxLocalFileID );
                        return false;
                    }
                }
                return true;
            }

            /**
             * @brief 월드 설정은 필수다 — 없으면 스트리밍 여부를 지어내지 않고 읽지 않는다. 읽고 검증해 @p outSettings 에 담는다.
             * @return 요소가 없거나 읽지 못하거나 쓸 수 없으면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool readSceneSettings( const XMLNode& root, string_view sceneName, string_view absPath, SceneSettings& outSettings )
            {
                const XMLNode sceneSettingsNode = root.findChild( SceneSettings::kElementName );
                if ( sceneSettingsNode.isValid() == false )
                {
                    SW_LOG_ERROR_ID( "SceneDocument.SceneNoSceneNot", "Scene has no <%#> in %# - the scene is not loaded", SceneSettings::kElementName, absPath );
                    return false;
                }
                const bool bSceneSettingsRead = XMLSerializer::deserialize( &outSettings, *SceneSettings::StaticType(), sceneSettingsNode.toString() ).isRead();
                if ( bSceneSettingsRead == false || ValidationContext::validateAndReport( outSettings, sceneName ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneDocument.SceneCouldNotRead", "Scene <%#> could not be read or is not usable in %# - the scene is not loaded", SceneSettings::kElementName, absPath );
                    return false;
                }
                return true;
            }

            /** @brief 루트 `<Scene>` 이 받는 자식 원소 이름이면 true 입니다. 자식을 이름으로 골라 읽으므로 읽기가 다른 이름을 알리게 한다. */
            static bool isRootChildName( const utf8* pName ) { return XMLNode::isSameName( pName, SceneSettings::kElementName ) || XMLNode::isSameName( pName, kGameObjectNodes ); }
            /** @brief 씬 오브젝트 원소가 받는 자식 원소 이름이면 true 입니다. */
            static bool isGameObjectChildName( const utf8* pName ) { return XMLNode::isSameName( pName, kGameObject ) || XMLNode::isSameName( pName, PrefabOverrides::kRootName ); }

            /**
             * @brief `<Entity>` 요소 하나를 읽습니다. 씬 오브젝트마다 0 이 아닌 파일 id 가 있다(`Scene::serializeToDocument` 가 늘 적는다) — 없거나 못 읽는 문서는 받지 않는다.
             *        부착 · 핸들이 이 값으로 부모를 가리키고, 쿠커는 이 값으로 씬 오브젝트를 찾는다.
             * @return 파일 id 가 없거나 틀리면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool readGameObjectNode( const XMLNode& gameObjectElement, string_view absPath, SceneDocument::GameObjectNode& outNode )
            {
                // 칸 · 0 이 아닌 id 는 GameObjectParams 의 PROPERTY 가 본다.
                ValidationContext context( absPath );
                auto [params, bParamsRead] = XMLFields::readProperties<GameObjectParams>( gameObjectElement, context, nullptr, &isGameObjectChildName );
                const bool bChildrenOnce   = gameObjectElement.reportRepeatedChild( PrefabOverrides::kRootName, context ) && gameObjectElement.reportRepeatedChild( kGameObject, context );
                (void)context.report();
                if ( bParamsRead == false || bChildrenOnce == false )
                {
                    SW_LOG_ERROR_ID( "SceneDocument.GameObjectNoValidId", "Entity '%#' is not readable in %# - the scene is not loaded", params._name, absPath );
                    return false;
                }
                outNode._fileID        = params._id;
                outNode._name          = std::move( params._name );
                outNode._prefab        = params._prefab.path();
                outNode._sceneInstance = params._scene.path();
                parseDataLayers( params._layers, outNode._listDataLayer );

                const XMLNode overrideNode = gameObjectElement.findChild( PrefabOverrides::kRootName );
                if ( overrideNode.isValid() )
                    outNode._prefabOverrideXML = overrideNode.toString();

                XMLNode stateNode = gameObjectElement.findChild( kGameObject );
                // 서브트리는 XML 문서가 쓴다(`XMLNode::toString`) — 손으로 쓰면 속성 값의 줄바꿈이 그대로 적혀 다시 읽을 때 공백이 된다
                // (XML 속성 값 정규화 — 여러 줄 대사 · 설명이 한 줄로).
                if ( stateNode.isValid() )
                    outNode._embeddedXML = stateNode.toString();

                if ( outNode._name.empty() )
                    outNode._name = kDefaultGameObject;
                const bool bInstanceShapeInvalid = outNode._prefab.empty() == false || outNode._embeddedXML.empty();
                if ( outNode._sceneInstance.empty() == false && bInstanceShapeInvalid )
                {
                    SW_LOG_ERROR_ID( "SceneDocument.InstanceAnchorShape", "Scene instance '%#' in %# must hold a <%#> with its transform and no prefab - the scene is not loaded", outNode._name, absPath, kGameObject );
                    return false;
                }
                // 상태가 실린 씬 오브젝트의 덮어쓰기는 씬 상속의 자식이 적은 차이다 — 인스턴스 멤버와 같이 상태 위에 얹는다.
                const bool bStateDelta = outNode._sceneInstance.empty() && outNode._prefab.empty() && outNode._embeddedXML.empty() == false && outNode._prefabOverrideXML.empty() == false;
                if ( bStateDelta )
                {
                    outNode._listInstanceOverrideXML.push_back( std::move( outNode._prefabOverrideXML ) );
                    outNode._prefabOverrideXML.clear();
                }
                return true;
            }
        };
    } // namespace

    const FormatDesc SceneDocument::kBinFormat{ "SWSC", 2 };

    SW_ASSET_TYPE( Scene, SceneDocument::kAssetType );
    SW_DATA_INHERITANCE_SCHEMA( Scene, &SceneDocumentInternal::makeInheritanceSchema );

    struct SceneDocument::FileFormat
    {
        bool ( SceneDocument::*_read )( const AssetID& );
        bool ( SceneDocument::*_write )( const AbsolutePath& ) const;
        SerializeFormat _format;

        /** @brief @p format 의 줄입니다. 씬 파일 형식이 아니면 nullptr 입니다. */
        static const FileFormat* find( SerializeFormat format )
        {
            static constexpr FileFormat kArrFormat[] = {
                {   &SceneDocument::readXMLAsset, &SceneDocument::writeXMLSource,    SerializeFormat::XML},
                {&SceneDocument::readBinaryAsset,    &SceneDocument::writeBinary, SerializeFormat::Binary},
            };
            return VectorUtil::findBy<&FileFormat::_format>( kArrFormat, format );
        }
    };

    bool SceneDocument::load( const AssetID& assetID, const SerializeFormat format )
    {
        const FileFormat* const pFile = FileFormat::find( format );
        if ( pFile == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneDocument.UnsupportedLoadFormat", "Scene '%#' is not loaded - scenes are XML or binary, not %#", assetID.view(), EnumNameCache::getEnumName( format ) );
            return false;
        }
        return ( this->*pFile->_read )( assetID );
    }

    bool SceneDocument::readXMLAsset( const AssetID& assetID )
    {
        vector<string> listChain;
        return loadChained( assetID, listChain );
    }

    bool SceneDocument::readBinaryAsset( const AssetID& assetID )
    {
        return StagedRead::into( *this, [&assetID]( SceneDocument& staged )
        { return staged.readBinary( assetID ); } );
    }

    bool SceneDocument::loadChained( const AssetID& assetID, vector<string>& inoutListChain )
    {
        return StagedRead::into( *this, [&]( SceneDocument& staged )
        {
            staged._sourcePath = assetID.str();
            ScopedAssetLoad loadScope( "Scene", assetID.view() );
            XMLDocument     doc;
            AssetReadOrigin origin;
            string          baseID; // 펼친 글에는 `_base` 가 없다 - 저장이 부모와의 차이로 쓰려고 원문에서 받는다
            const bool      bRead = DataDocumentUtil::loadAssetAs( doc, assetID, AssetComposer::forSchema( &SceneDocumentInternal::makeInheritanceSchema ), &origin, &baseID );
            return staged.readXMLSource( doc, bRead, origin, baseID, loadScope, inoutListChain );
        } );
    }

    bool SceneDocument::loadFromFile( const AbsolutePath& diskPath )
    {
        // 디스크 파일은 부르는 쪽이 이름(`loadFromFile`)으로 고른 것이다 — 에셋 id 읽기가 실패한 뒤 넘어오는 길이 아니다.
        return StagedRead::into( *this, [&]( SceneDocument& staged )
        {
            staged._sourcePath = diskPath.str();
            ScopedAssetLoad loadScope( "Scene", diskPath.str() );
            XMLDocument     doc;
            // 에셋 id 읽기와 같은 규칙으로 펼친다 — 날것으로 읽으면 쿠킹본에만 조건(`_when`)이 풀리지 않는다(개발 실행은 푼다).
            string         baseID;
            const bool     bRead = DataDocumentUtil::loadDataFileAs( doc, diskPath, AssetComposer::forSchema( &SceneDocumentInternal::makeInheritanceSchema ), &baseID );
            vector<string> listChain;
            return staged.readXMLSource( doc, bRead, AssetReadOrigin::makeLooseFile( diskPath ), baseID, loadScope, listChain );
        } );
    }

    bool SceneDocument::readXMLSource( XMLDocument& doc, const bool bRead, const AssetReadOrigin& origin, const string& flattenedBaseID, ScopedAssetLoad& loadScope, vector<string>& inoutListChain )
    {
        const string sourceName = origin.toString();
        if ( bRead == false )
        {
            // 없는 파일과 깨진 파일을 가른다(구문 오류를 "File not found" 로 알리지 않는다).
            if ( doc.isLastErrorNotFound() )
                SW_LOG_ERROR_ID( "Scene.FileNotFound", "Scene not loaded - %#", doc.getLastError() );
            else
                SW_LOG_ERROR_ID( "Scene.FileUnreadable", "Scene not loaded - %#", doc.getLastError() );
            return false;
        }
        loadScope.beginPhase( AssetLoadPhase::Decode );

        XMLNode root = doc.getRoot( SceneDocumentInternal::kRoot );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.MissingRootScene", "Missing root <Scene>: %#", sourceName );
            return false;
        }

        // 씬 상속: 두 입구(에셋 id · 디스크)가 부모 위에 차이를 얹어 한 벌로 펼친 글을 넘긴다(Godot 씬 상속 · 유니티 Prefab Variant 와 같은 모델). 부모는 `AssetIO` 로 읽으므로 쿠킹 입력이 된다.
        _baseScenePath = flattenedBaseID;

        if ( AssetXMLFormat::upgradeToCurrentXMLVersion( kAssetType, root ) == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.FormatVersionMismatch", "formatVersion mismatch: %#", sourceName );
            return false;
        }

        // 씬 · 씬 오브젝트의 값은 속성에만 있다(`saveToFile` 이 쓰는 모양).
        auto [rootParams, bRootParamsRead] = XMLFields::readPropertiesAndReport<SceneRootParams>( root, sourceName, nullptr, &SceneDocumentInternal::isRootChildName );
        if ( bRootParamsRead == false )
            return false;
        const XMLNode     gameObjectElements = root.findChild( SceneDocumentInternal::kGameObjectNodes );
        ValidationContext nodeContext( sourceName );
        const bool        bNodesKnown = gameObjectElements.reportUnknownChildren( SceneDocumentInternal::kArrGameObjectNodesChild, nodeContext );
        const bool        bRootOnce   = root.reportRepeatedChild( SceneSettings::kElementName, nodeContext ) && root.reportRepeatedChild( SceneDocumentInternal::kGameObjectNodes, nodeContext );
        (void)nodeContext.report();
        if ( bNodesKnown == false || bRootOnce == false )
            return false;
        _name = rootParams._name.empty() ? PathUtil::removeExtension( PathUtil::getFileNamePart( origin.getItemPath() ) ) : rootParams._name;

        if ( SceneDocumentInternal::readSceneSettings( root, _name, sourceName, _sceneSettings ) == false )
            return false;

        for ( const XMLNode gameObjectElement : gameObjectElements.children( SceneDocumentInternal::kNode ) )
        {
            GameObjectNode node{};
            if ( SceneDocumentInternal::readGameObjectNode( gameObjectElement, sourceName, node ) == false )
                return false;
            _listGameObjectNode.push_back( std::move( node ) );
        }

        if ( expandSceneInstances( sourceName, inoutListChain ) == false || SceneDocumentInternal::validateDataLayersDeclared( *this, sourceName ) == false )
            return false;

        _bValid = true;
        loadScope.setSucceeded();
        SW_LOG_INFO_ID( "SceneDocument.LoadedEntities", "Loaded '%#' (%# entities) from %#",
                        _name, static_cast<uint32>( _listGameObjectNode.size() ), sourceName );
        return true;
    }

    uint64 SceneDocument::computeInstanceIDScope( const uint64 anchorFileID )
    {
        // 값을 고루 퍼뜨리는 고정 섞기(splitmix64) — 작은 파일 id 와 겹치지 않게 넓은 값을 만든다. 저장본의 id 가 이 값에 달려 있으므로 바꾸면 안 된다.
        const uint64 mixed = RandomMix::mix64( anchorFileID + RandomMix::kGoldenRatio64 );
        return mixed != 0 ? mixed : 1;
    }

    void SceneDocument::rebaseMember( GameObjectNode& inoutMember, const uint64 anchorFileID, string_view anchorName )
    {
        // 내부 문서의 평평한 id · 범위에 이 앵커의 범위를 XOR 한다 — 글 상태의 내부 id 가 그대로 이 문서의 평평한 id 로 옮겨 간다.
        const uint64 scope                = computeInstanceIDScope( anchorFileID );
        inoutMember._instanceAnchorFileID = inoutMember._instanceAnchorFileID == 0 ? anchorFileID : ( inoutMember._instanceAnchorFileID ^ scope );
        inoutMember._fileID ^= scope;
        inoutMember._idScope ^= scope;
        makeInstanceMemberName( inoutMember._name, anchorName, inoutMember._name );
    }

    void SceneDocument::makeInstanceMemberName( string& outName, string_view anchorName, string_view memberName )
    {
        // 다 지은 뒤에 @p outName 에 쓴다 — @p memberName 이 @p outName 을 가리켜도 된다
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "%#%#%#", anchorName, SceneDocumentInternal::kInstanceNameSeparator, memberName );
        outName = builder.toString();
    }

    bool SceneDocument::splitInstancePartPath( string_view partPath, uint64& outAnchorFileID, string_view& outRelativePath )
    {
        const size_t separator = partPath.find( '/' );
        if ( separator == string_view::npos )
            return false;
        outAnchorFileID = 0;
        // 넘치는 앵커 글을 감아 읽으면 다른 인스턴스의 id 범위와 겹친다.
        if ( StringUtil::parseDecimalDigits( partPath.substr( 0, separator ), outAnchorFileID ) == false )
            return false;
        outRelativePath = partPath.substr( separator + 1 );
        return outAnchorFileID != 0 && outRelativePath.empty() == false;
    }

    bool SceneDocument::expandSceneInstances( string_view sourceName, vector<string>& inoutListChain )
    {
        bool bHasAnchor = false;
        for ( const GameObjectNode& node : _listGameObjectNode )
        {
            bHasAnchor = bHasAnchor || node._sceneInstance.empty() == false;
        }
        if ( bHasAnchor == false )
            return true;

        // 자기 포함은 사슬로 잡는다. 디스크 입구로 연 맨 위 씬은 경로 모양이 달라 한 겹 더 돈 뒤에 잡힌다.
        inoutListChain.push_back( PathUtil::normalizePath( _sourcePath ).str() );
        // 깊이 상한은 엔진의 사본이다(씬 로드 워커가 `EngineConfig` 를 직접 읽으면 설정 제자리 덮기와 겹친다). 없으면 대신 읽지 않고 진다.
        const optional<uint32> maxDepth = engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth();
        if ( maxDepth.has_value() == false )
        {
            DataInheritance::reportNoDepthLimit( sourceName );
            return false;
        }
        if ( inoutListChain.size() > *maxDepth )
        {
            SW_LOG_ERROR_ID( "SceneDocument.InstanceTooDeep", "Scene instances in %# nest deeper than %# levels - the scene is not loaded", sourceName, *maxDepth );
            return false;
        }

        vector<GameObjectNode> listExpanded;
        listExpanded.reserve( _listGameObjectNode.size() );
        vector<PrefabPartOverride> listPart;
        for ( const GameObjectNode& anchor : _listGameObjectNode )
        {
            listExpanded.push_back( anchor );
            if ( anchor._sceneInstance.empty() )
                continue;
            GameObjectNode& expandedAnchor = listExpanded.back();

            const string instancePath = PathUtil::normalizePath( anchor._sceneInstance ).str();
            for ( const string& chainPath : inoutListChain )
            {
                if ( chainPath != instancePath )
                    continue;
                SW_LOG_ERROR_ID( "SceneDocument.InstanceCycle", "Scene instance '%#' in %# includes '%#', which already includes this scene - the scene is not loaded", anchor._name, sourceName, anchor._sceneInstance );
                return false;
            }
            SceneDocument inner{};
            if ( inner.loadChained( AssetID{ anchor._sceneInstance }, inoutListChain ) == false )
            {
                SW_LOG_ERROR_ID( "SceneDocument.InstanceNotLoaded", "Scene instance '%#' in %# could not load '%#' - the scene is not loaded", anchor._name, sourceName, anchor._sceneInstance );
                return false;
            }
            if ( PrefabOverrides::collectPartOverrides( anchor._prefabOverrideXML, listPart ) == false )
                return false;
            expandedAnchor._instancePacking = inner._sceneSettings.usesStaticMeshPacking() ? SceneInstancePacking::StaticMeshes : SceneInstancePacking::Separate;

            // 레이어 이름은 전역 집합이다. 같은 이름을 바깥이 선언했으면 바깥의 처음 상태가 이긴다.
            for ( const SceneDataLayerDef& layer : inner._sceneSettings._listDataLayer )
            {
                if ( _sceneSettings.findDataLayer( layer._name ) != nullptr )
                    continue;
                _sceneSettings._listDataLayer.push_back( layer );
                _sceneSettings._listDataLayer.back()._bInherited = true;
            }

            vector<uint8> listPartUsed( listPart.size(), SW_FALSE );
            // 부품 경로 → 덮어쓰기 번호들(같은 경로가 여럿일 수 있다). 멤버마다 덮어쓰기 목록 전체를 훑지 않는다(멤버 수 × 덮어쓰기 수).
            unordered_map<string, vector<size_t>> mapPartIndex;
            for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
            {
                mapPartIndex[listPart[partIndex]._partPath].push_back( partIndex );
            }
            for ( GameObjectNode& member : inner._listGameObjectNode )
            {
                const string partPath = member._instancePartPath.empty() ? sw::to_string( member._fileID ) : member._instancePartPath;
                rebaseMember( member, anchor._fileID, anchor._name );
                member._instancePartPath = PrefabPartOverride::joinPath( sw::to_string( anchor._fileID ), partPath );
                member._instanceTopOverrideXML.clear();
                const auto partIt = mapPartIndex.find( partPath );
                if ( partIt != mapPartIndex.end() )
                {
                    for ( const size_t partIndex : partIt->second )
                    {
                        listPartUsed[partIndex]        = SW_TRUE;
                        member._instanceTopOverrideXML = listPart[partIndex]._overrideXML;
                        member._listInstanceOverrideXML.push_back( listPart[partIndex]._overrideXML );
                    }
                }
                member._listDataLayer.insert( member._listDataLayer.end(), anchor._listDataLayer.begin(), anchor._listDataLayer.end() );
                VectorUtil::sortUnique( member._listDataLayer );
                listExpanded.push_back( std::move( member ) );
            }
            // 프리팹에서 사라진 대상의 덮어쓴 값과 같다 — 내부 씬을 고쳤다고 바깥 씬이 읽히지 않으면 안 된다. 경고하고 얹지 않으며, 저장은 앵커가 읽은 것을 다시 적는다(`Scene::collectSceneInstanceParts`).
            for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
            {
                if ( listPartUsed[partIndex] == SW_FALSE )
                {
                    SW_LOG_WARNING_ID( "SceneDocument.InstancePartUnused", "씬 인스턴스 '%#' 의 덮어쓰기가 가리키는 오브젝트 '%#' 가 '%#' 에 없다 - 얹지 않고 남긴다", anchor._name, listPart[partIndex]._partPath,
                                       anchor._sceneInstance );
                }
            }
        }
        inoutListChain.pop_back();

        if ( SceneDocumentInternal::validateFileIDs( listExpanded, sourceName ) == false )
            return false;
        _listGameObjectNode = std::move( listExpanded );
        return true;
    }

    void SceneDocument::stripAuthoringInstanceData()
    {
        const auto stripNodes = []( vector<GameObjectNode>& listNode )
        {
            for ( GameObjectNode& node : listNode )
            {
                if ( node._sceneInstance.empty() == false )
                    node._prefabOverrideXML.clear();
                node._sceneInstance.clear();
                node._instancePartPath.clear();
                node._instanceTopOverrideXML.clear();
            }
        };
        stripNodes( _listGameObjectNode );
        for ( StreamingCell& cell : _listStreamingCell )
        {
            stripNodes( cell._listGameObjectNode );
        }
        _baseScenePath.clear();
    }

    bool SceneDocument::saveToFile( const AbsolutePath& absPath ) const
    {
        return save( absPath, SerializeFormat::XML );
    }

    bool SceneDocument::save( const AbsolutePath& absPath, const SerializeFormat format ) const
    {
        const FileFormat* const pFile = FileFormat::find( format );
        if ( pFile == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneDocument.UnsupportedSaveFormat", "Scene '%#' is not saved - scenes are XML or binary, not %#", _name, EnumNameCache::getEnumName( format ) );
            return false;
        }
        return ( this->*pFile->_write )( absPath );
    }

    bool SceneDocument::writeXMLSource( const AbsolutePath& absPath ) const
    {
        XMLDocument fileDoc;
        XMLDocument completeDoc;
        const bool  bBuilt = writeXMLDocument( fileDoc, AssetFieldWrite::OmitDefaults ) && writeXMLDocument( completeDoc, AssetFieldWrite::WriteAll );
        if ( bBuilt == false )
            return false;
        // 기본값과 같은 칸을 뺐다 — 조건(`_when`)이 정한 칸의 되돌림은 모든 칸을 쓴 짝에서 본다.
        if ( AssetSaveUtil::saveText( absPath, AssetSaveUtil::SaveText::makeWithComplete( fileDoc.saveToString(), completeDoc.saveToString() ) ) == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.FailedWrite", "Failed to write: %#", absPath.str() );
            return false;
        }
        SW_LOG_INFO_ID( "SceneDocument.SavedEntities", "Saved '%#' (%# entities) -> %#",
                        _name, static_cast<uint32>( _listGameObjectNode.size() ), absPath.str() );
        return true;
    }

    bool SceneDocument::saveDelta( const AbsolutePath& absPath, const SceneDocument& parent ) const
    {
        XMLDocument fullDoc;
        XMLDocument parentDoc;
        const bool  bFullBuilt = _baseScenePath.empty() == false && writeXMLDocument( fullDoc, AssetFieldWrite::WriteAll );
        if ( bFullBuilt == false || parent.writeXMLDocument( parentDoc, AssetFieldWrite::WriteAll ) == false )
            return false;
        if ( AssetSaveUtil::saveDelta( absPath, fullDoc.getRoot().toString(), parentDoc.getRoot().toString(), SceneDocumentInternal::makeInheritanceSchema(), _baseScenePath ) == false )
            return false;
        SW_LOG_INFO_ID( "SceneDocument.SavedDelta", "Saved '%#' as a difference from '%#' -> %#", _name, _baseScenePath, absPath.str() );
        return true;
    }

    bool SceneDocument::writeXMLDocument( XMLDocument& outDoc, const AssetFieldWrite fieldWrite ) const
    {
        // 셀로 나눈 문서는 쿠킹본이다. XML 에는 셀이 없으므로 쓰면 셀의 씬 오브젝트가 사라진다.
        if ( _listStreamingCell.empty() == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.SceneSplitStreamingCells", "Scene '%#' is split into %# streaming cells (a cooked scene) - it is not saved as XML", _name,
                             static_cast<uint32>( _listStreamingCell.size() ) );
            return false;
        }
        // 읽는 쪽이 받지 않는 월드 설정은 쓰지 않는다.
        if ( ValidationContext::validateAndReport( _sceneSettings, _name ) == false )
            return false;

        const bool bOmitDefaults = fieldWrite == AssetFieldWrite::OmitDefaults;
        XMLNode    root          = outDoc.appendRoot( SceneDocumentInternal::kRoot );
        AssetXMLFormat::writeXMLVersion( root, kAssetType._formatVersion );
        XMLFields::writeProperties( root, SceneRootParams{ _name } );
        {
            // 펼침이 들여온 레이어 선언은 내부 씬의 것이다. 다시 읽으면 펼침이 또 들여온다.
            SceneSettings fileSettings = _sceneSettings;
            (void)VectorUtil::removeIf( fileSettings._listDataLayer, []( const SceneDataLayerDef& layer )
            { return layer._bInherited; } );
            XMLDocument                sceneSettingsDoc;
            const SerializeWriteParams settingsParams = bOmitDefaults ? SerializeWriteParams().withoutDefaults() : SerializeWriteParams();
            if ( sceneSettingsDoc.parse( XMLSerializer::serialize( &fileSettings, *SceneSettings::StaticType(), settingsParams ) ) == false )
            {
                SW_LOG_ERROR_ID( "SceneDocument.SceneWorldSettingsCould", "Scene '%#' world settings could not be written - the scene is not saved", _name );
                return false;
            }
            root.appendClone( sceneSettingsDoc.getRoot() );
        }
        vector<string> listState;
        listState.reserve( _listGameObjectNode.size() );
        for ( const GameObjectNode& gameObjectNode : _listGameObjectNode )
        {
            listState.push_back( gameObjectNode._embeddedXML );
        }
        if ( bOmitDefaults )
            PrefabOverrides::omitDefaultValues( listState );

        XMLNode gameObjectElements = root.appendChild( SceneDocumentInternal::kGameObjectNodes );
        for ( size_t nodeIndex = 0; nodeIndex < _listGameObjectNode.size(); ++nodeIndex )
        {
            const GameObjectNode& gameObjectNode = _listGameObjectNode[nodeIndex];
            // 읽는 쪽(XML `load`)이 받지 않는 모양은 쓰지 않는다.
            if ( gameObjectNode._fileID == 0 )
            {
                SW_LOG_ERROR_ID( "SceneDocument.GameObjectNoIdScene", "Entity '%#' has no id - scene '%#' is not saved", gameObjectNode._name, _name );
                return false;
            }
            // 펼친 멤버는 파일의 씬 오브젝트가 아니다 — 앵커가 다시 펼친다. 펼친 문서를 그대로 쓰면 평평한 id 의 사본이 파일에 굳는다(`Scene::serializeToDocument` 는 앵커로 되돌려 쓴다).
            if ( gameObjectNode._instanceAnchorFileID != 0 )
            {
                SW_LOG_ERROR_ID( "SceneDocument.ExpandedMemberNotSaved", "Entity '%#' is an expanded scene instance member - scene '%#' is not saved", gameObjectNode._name, _name );
                return false;
            }
            XMLNode gameObjectElement = gameObjectElements.appendChild( SceneDocumentInternal::kNode );
            XMLFields::writeProperties( gameObjectElement, GameObjectParams{ gameObjectNode._fileID, gameObjectNode._name, AssetRef<PrefabAsset>{ gameObjectNode._prefab }, AssetRef<SceneDocument>{ gameObjectNode._sceneInstance }, StringUtil::join( gameObjectNode._listDataLayer, "," ) } );
            // 상태 위의 차이는 읽을 때 인스턴스 덮어쓰기 목록으로 옮겼다(`readGameObjectNode` 의 `bStateDelta`). 파일에서는 같은 원소다 — 빠지면 짓지 않은 레이어의 노드를 다시 쓸 때 차이가 사라진다.
            const bool    bStateDelta = gameObjectNode._prefabOverrideXML.empty() && gameObjectNode._listInstanceOverrideXML.empty() == false;
            const string& overrideXML = bStateDelta ? gameObjectNode._listInstanceOverrideXML.front() : gameObjectNode._prefabOverrideXML;
            if ( overrideXML.empty() == false )
            {
                XMLDocument overrideDoc;
                if ( overrideDoc.parse( overrideXML ) )
                    gameObjectElement.appendClone( overrideDoc.getRoot() );
                else
                    SW_LOG_ERROR_ID( "SceneDocument.GameObjectPrefabOverridesNot", "Entity '%#' has prefab overrides that are not XML - they are not written", gameObjectNode._name );
            }
            if ( listState[nodeIndex].empty() == false )
            {
                XMLDocument goDoc;
                if ( goDoc.parse( listState[nodeIndex] ) )
                {
                    XMLNode goRoot = goDoc.getRoot();
                    if ( goRoot.isValid() )
                        gameObjectElement.appendClone( goRoot );
                }
            }
        }

        return true;
    }

    bool SceneDocument::readBinary( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        _sourcePath            = path;

        // 낱개 파일 허용 정책(OS 절대 경로 · 작업 경로 포함)은 `AssetIO` 한 곳이 본다 — 실패 뒤 디스크를 다시 열지 않는다.
        // 고정 머리와 머리(이름 · 월드 설정 · 늘 올라 있는 씬 오브젝트 · 셀 색인)만 구간으로 읽는다 — 셀 내용은 스트리밍이 셀을 올릴 때 읽는다.
        const string  absPath{ path };
        vector<uint8> fixedHead;
        if ( AssetIO::readBinaryAsset( assetID, ByteRange{ 0, SceneDocumentInternal::kFixedHeadBytes }, fixedHead ) == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.BinaryReadFailedToo", "Binary read failed or too small: %#", absPath );
            return false;
        }
        Archive fixedArch( fixedHead.data(), fixedHead.size() );
        if ( fixedArch.readFormatHeader( kBinFormat, absPath ) == false )
            return false;
        uint64 headSize{ 0 };
        uint64 contentSize{ 0 };
        fixedArch >> headSize >> contentSize;
        vector<uint8> head;
        const bool    bHeadRead = headSize > SceneDocumentInternal::kFixedHeadBytes &&
                                  AssetIO::readBinaryAsset( assetID, ByteRange{ SceneDocumentInternal::kFixedHeadBytes, headSize - SceneDocumentInternal::kFixedHeadBytes }, head );
        if ( fixedArch.isError() || bHeadRead == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.BinarySceneHeadUnreadable", "Binary scene head (%# bytes) could not be read: %#", headSize, absPath );
            return false;
        }
        Archive arch( head.data(), head.size() );

        arch >> _name;
        if ( BinarySerializer::deserialize( &_sceneSettings, *SceneSettings::StaticType(), arch ).isRead() == false || ValidationContext::validateAndReport( _sceneSettings, _name ) == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.BinarySceneWorldSettings", "Binary scene world settings could not be read or are not usable: %#", absPath );
            return false;
        }

        if ( SceneDocumentInternal::readGameObjects( arch, _listGameObjectNode, absPath ) == false || SceneDocumentInternal::validateFileIDs( _listGameObjectNode, absPath ) == false )
            return false;

        uint32 cellCount{ 0 };
        cellCount = arch.readCount( SceneDocumentInternal::kMinBytesPerCell );
        if ( arch.isError() )
        {
            SW_LOG_ERROR_ID( "SceneDocument.BinarySceneClaimsStreaming", "Binary scene claims more streaming cells than can fit in its %# remaining bytes: %#", arch.getRemainingBytes(), absPath );
            return false;
        }
        // 셀은 스트리밍하는 씬에만 있다 — 스트리밍하지 않는 씬에 셀이 있으면 그 씬 오브젝트는 아무도 올리지 않는다.
        if ( cellCount > 0 && _sceneSettings._bStreaming == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.BinarySceneStreamingCells", "Binary scene has %# streaming cells but does not stream: %#", cellCount, absPath );
            return false;
        }
        _listStreamingCell.resize( cellCount );
        for ( StreamingCell& cell : _listStreamingCell )
        {
            arch >> cell._cell._x >> cell._cell._z;
            const bool bLayersRead = SceneDocumentInternal::readTextList( arch, cell._listDataLayer );
            arch >> cell._contentOffset >> cell._contentSize >> cell._hlodFileID;
            arch >> cell._contentBounds._minX >> cell._contentBounds._minZ >> cell._contentBounds._maxX >> cell._contentBounds._maxZ;
            const bool bFileIDsRead = SceneDocumentInternal::readFileIDList( arch, cell._listFileID );
            // NaN · 무한 경계(손댄 파일)는 `Archive` 의 실수 읽기가 오류로 막는다. 덮는 셀 수의 상한은 받는 쪽(`SceneStreamingSubsystem::Grid::begin`)이 메모리 문서와 함께 본다.
            const bool bCellRead = bLayersRead && bFileIDsRead;
            if ( bCellRead == false || arch.isError() )
            {
                SW_LOG_ERROR_ID( "SceneDocument.BinarySceneStreamCorrupted", "Binary scene stream corrupted in %#", absPath );
                return false;
            }
        }
        arch >> _maxCellFileID;
        // 씬의 다음 파일 id 가 이 값 + 1 이다. 상한을 넘으면 0 으로 감긴다.
        if ( _maxCellFileID > kMaxLocalFileID )
        {
            SW_LOG_ERROR_ID( "SceneDocument.FileIDTooLarge", "Binary scene cells claim the file id %#, above the limit %# in %#", _maxCellFileID, kMaxLocalFileID, absPath );
            return false;
        }
        // 셀 내용은 머리 바로 뒤부터다 — 구간을 파일 안 절대 위치로 바꾸고 내용 영역을 넘는 구간은 받지 않는다(런타임 읽기가 `OutOfRange` 로 지기 전에 여기서 멈춘다).
        const uint64 contentBase = headSize;
        for ( StreamingCell& cell : _listStreamingCell )
        {
            const bool bRangeOutside = cell._contentSize == 0 || ByteReader::isRangeInside( cell._contentOffset, cell._contentSize, contentSize ) == false;
            if ( bRangeOutside )
            {
                SW_LOG_ERROR_ID( "SceneDocument.BinarySceneCellOutside", "Binary scene cell (%#, %#) content lies outside the file in %#", cell._cell._x, cell._cell._z, absPath );
                return false;
            }
            cell._contentOffset += contentBase;
        }

        if ( arch.isError() )
        {
            SW_LOG_ERROR_ID( "SceneDocument.BinarySceneStreamCorrupted", "Binary scene stream corrupted in %#", absPath );
            return false;
        }

        _bValid = true;
        SW_LOG_INFO_ID( "SceneDocument.LoadedEntitiesBinary", "Loaded '%#' (%# entities) from binary %#", _name, static_cast<uint32>( computeTotalGameObjectCount() ), absPath );
        if ( cellCount > 0 )
            SW_LOG_INFO_ID( "SceneDocument.SceneStreamingCells", "Scene '%#' has %# streaming cells", _name, cellCount );
        return true;
    }

    bool SceneDocument::writeBinary( const AbsolutePath& absPath ) const
    {
        // 읽는 쪽이 받지 않는 월드 설정 · 셀은 쓰지 않는다.
        if ( ValidationContext::validateAndReport( _sceneSettings, _name ) == false )
            return false;
        if ( _listStreamingCell.empty() == false && _sceneSettings._bStreaming == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.SceneStreamingCellsBut", "Scene '%#' has streaming cells but does not stream - not saved", _name );
            return false;
        }

        // 고정 머리 · 머리(이름 · 월드 설정 · 늘 올라 있는 씬 오브젝트 · 셀 색인) · 셀 내용을 아카이브 하나에 차례로 쓴다.
        // 뒤에야 아는 칸(고정 머리의 두 길이 · 색인의 셀 구간)은 자리를 비워 두고 채운다 — 따로 지어 다시 복사하지 않는다.
        Archive file;
        file.writeFormatHeader( kBinFormat );
        const uint64 lengthOffset = file.getSize();
        file << uint64{ 0 } << uint64{ 0 };
        file << _name;
        if ( BinarySerializer::serialize( &_sceneSettings, *SceneSettings::StaticType(), file ) == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.SceneWorldSettingsCould2", "Scene '%#' world settings could not be written - not saved", _name );
            return false;
        }
        SceneDocumentInternal::writeGameObjects( file, _listGameObjectNode );
        // 색인 뒤에 셀 내용을 셀마다 잇는다. 색인만 읽은 문서(내용이 파일에 남은 셀)는 다시 쓸 내용이 없다.
        vector<uint64> listRangeOffset; // 셀마다 구간(시작 · 길이) 칸의 자리
        listRangeOffset.reserve( _listStreamingCell.size() );
        file << static_cast<uint32>( _listStreamingCell.size() );
        for ( const StreamingCell& cell : _listStreamingCell )
        {
            if ( cell.hasFileContent() )
            {
                SW_LOG_ERROR_ID( "SceneDocument.SceneCellContentNotRead", "Scene '%#' cell (%#, %#) content was not read into memory - not saved", _name, cell._cell._x, cell._cell._z );
                return false;
            }
            file << cell._cell._x << cell._cell._z;
            SceneDocumentInternal::writeTextList( file, cell._listDataLayer );
            listRangeOffset.push_back( file.getSize() );
            file << uint64{ 0 } << uint64{ 0 } << cell._hlodFileID;
            file << cell._contentBounds._minX << cell._contentBounds._minZ << cell._contentBounds._maxX << cell._contentBounds._maxZ;
            file << static_cast<uint32>( cell._listGameObjectNode.size() );
            for ( const GameObjectNode& node : cell._listGameObjectNode )
            {
                file << node._fileID;
            }
        }
        // 셀 씬 오브젝트의 가장 큰 파일 id — 런타임은 셀 내용을 읽지 않고도 새 파일 id 를 이 위에서 고른다.
        uint64 maxCellFileID = 0;
        for ( const StreamingCell& cell : _listStreamingCell )
        {
            maxCellFileID = MathUtil::max( maxCellFileID, computeMaxFileID( cell._listGameObjectNode ) );
        }
        file << maxCellFileID;

        const uint64 headSize = file.getSize();
        for ( size_t cellIndex = 0; cellIndex < _listStreamingCell.size(); ++cellIndex )
        {
            const uint64 contentStart = file.getSize();
            SceneDocumentInternal::writeGameObjects( file, _listStreamingCell[cellIndex]._listGameObjectNode );
            const uint64 arrRange[] = { contentStart - headSize, file.getSize() - contentStart };
            file.writeBytesAt( listRangeOffset[cellIndex], arrRange, sizeof( arrRange ) );
        }
        const uint64 arrLength[] = { headSize, file.getSize() - headSize };
        file.writeBytesAt( lengthOffset, arrLength, sizeof( arrLength ) );
        if ( file.isError() )
        {
            SW_LOG_ERROR_ID( "SceneDocument.SceneOverLimit", "Scene '%#' is over the archive length limit - not saved", _name );
            return false;
        }

        const bool bOk = file.saveToFile( absPath );
        if ( bOk )
        {
            SW_LOG_INFO_ID( "SceneDocument.SavedBinaryGameObjectsStreaming", "Saved binary '%#' (%# entities, %# streaming cells) -> %#", _name, static_cast<uint32>( computeTotalGameObjectCount() ),
                            static_cast<uint32>( _listStreamingCell.size() ), absPath.str() );
        }
        return bOk;
    }

    bool SceneDocument::readStreamingCellContent( const uint8* pData, uint64 size, vector<GameObjectNode>& outListNode, string_view sourcePath )
    {
        outListNode.clear();
        Archive    arch( pData, size );
        const bool bRead = pData != nullptr && SceneDocumentInternal::readGameObjects( arch, outListNode, sourcePath ) && arch.isError() == false;
        if ( bRead == false || SceneDocumentInternal::validateFileIDs( outListNode, sourcePath ) == false )
        {
            SW_LOG_ERROR_ID( "SceneDocument.CellContentCorrupted", "Streaming cell content (%# bytes) could not be read from %#", size, sourcePath );
            outListNode.clear();
            return false;
        }
        return true;
    }

    bool SceneDocument::writeStreamingCellContent( const vector<GameObjectNode>& listNode, vector<uint8>& outBytes )
    {
        outBytes.clear();
        Archive arch;
        SceneDocumentInternal::writeGameObjects( arch, listNode );
        if ( arch.isError() )
        {
            SW_LOG_ERROR_ID( "SceneDocument.CellContentOverLimit", "Streaming cell content of %# entities exceeds the archive limit - not written", listNode.size() );
            return false;
        }
        outBytes = arch.releaseBytes();
        return true;
    }

    bool SceneDocument::writeSavedNodes( const vector<GameObjectNode>& listNode, Archive& arch )
    {
        SceneDocumentInternal::writeGameObjects( arch, listNode );
        for ( const GameObjectNode& node : listNode )
        {
            if ( node._bStateLost )
            {
                SW_LOG_ERROR_ID( "SceneDocument.SavedNodeStateLost", "Saved entity '%#' lost its component state when it was captured - the saved list is not written", node._name );
                return false;
            }
            // 런타임 칸도 함께 싣는다 — 하위 레벨의 쿠킹 상태 범위, 상태가 적힌 월드 원점(`_worldOrigin`).
            arch << static_cast<uint8>( node._statePurpose ) << node._cookedStateIDScope << node._worldOrigin._x << node._worldOrigin._y << node._worldOrigin._z;
            arch << node._componentStateBytes << node._nestedOwnerFileID << string_view( node._nestedPrefab ) << string_view( node._nestedPartKey );
            arch << node._stateProcessToken << static_cast<uint32>( node._listStateReference.size() );
            for ( const StateReference& reference : node._listStateReference )
            {
                arch << reference._objectID << reference._fileID;
            }
        }
        if ( arch.isError() )
        {
            SW_LOG_ERROR_ID( "SceneDocument.SavedNodesOverLimit", "The saved entity list is over the length limit - it is not written" );
            return false;
        }
        return true;
    }

    bool SceneDocument::readSavedNodes( const uint8* pData, uint64 size, vector<GameObjectNode>& outListNode, string_view sourcePath, const uint64 wideFileID )
    {
        outListNode.clear();
        Archive arch( pData, size );
        // 다시 지을 때 부착 · 핸들이 파일 id 로 이어지므로 쿠킹 씬과 같은 규칙(0 · 겹침 거절)을 쓴다. 뜰 때 id 가 없던 것도 새 id 를 받았다(`Scene::captureCellNodes`).
        const bool bObjectsRead = pData != nullptr && SceneDocumentInternal::readGameObjects( arch, outListNode, sourcePath );
        if ( bObjectsRead == false || SceneDocumentInternal::validateFileIDs( outListNode, sourcePath, wideFileID ) == false )
        {
            outListNode.clear();
            return false;
        }
        for ( GameObjectNode& node : outListNode )
        {
            uint8 purpose{ 0 };
            arch >> purpose >> node._cookedStateIDScope >> node._worldOrigin._x >> node._worldOrigin._y >> node._worldOrigin._z;
            if ( arch.isError() || purpose >= static_cast<uint8>( SerializePurpose::Count ) )
            {
                SW_LOG_ERROR_ID( "SceneDocument.SavedNodePurposeInvalid", "Saved entity '%#' has no readable state purpose (%#) in %# - it is not used", node._name, static_cast<uint32>( purpose ),
                                 sourcePath );
                outListNode.clear();
                return false;
            }
            node._statePurpose = static_cast<SerializePurpose>( purpose );
            arch >> node._componentStateBytes >> node._nestedOwnerFileID >> node._nestedPrefab >> node._nestedPartKey;
            uint32 referenceCount{ 0 };
            arch >> node._stateProcessToken >> referenceCount;
            const bool bCountValid = arch.isError() == false && referenceCount <= arch.getRemainingBytes() / ( sizeof( uint64 ) * 2 );
            node._listStateReference.resize( bCountValid ? referenceCount : 0 );
            for ( StateReference& reference : node._listStateReference )
            {
                arch >> reference._objectID >> reference._fileID;
            }
            if ( arch.isError() || bCountValid == false )
            {
                SW_LOG_ERROR_ID( "SceneDocument.SavedNodeStateInvalid", "Saved entity '%#' has component state that cannot be read in %# - it is not used", node._name, sourcePath );
                outListNode.clear();
                return false;
            }
        }
        return true;
    }

    void SceneDocument::serializeSavedNodes( StateIO& io, vector<GameObjectNode>& inoutListNode, string_view sourcePath, const uint64 wideFileID )
    {
        if ( io.isWriting() )
        {
            Archive&     arch          = io.getArchive();
            const uint64 sectionOffset = arch.beginSection();
            if ( writeSavedNodes( inoutListNode, arch ) )
                arch.endSection( sectionOffset );
            else
                arch.setError(); // 쓰기 아카이브의 오류가 봉투 쓰기를 실패로 만든다(`StateIO::writeBytes`)
            return;
        }
        vector<uint8> bytes;
        if ( io.validate( io.getArchive().readSection( bytes ) ) )
            io.validate( readSavedNodes( bytes.data(), bytes.size(), inoutListNode, sourcePath, wideFileID ) );
    }

    uint64 SceneDocument::computeMaxFileID( const vector<GameObjectNode>& listNode )
    {
        uint64 maxFileID = 0;
        for ( const GameObjectNode& node : listNode )
        {
            if ( node._instanceAnchorFileID == 0 )
                maxFileID = MathUtil::max( maxFileID, node._fileID );
        }
        return maxFileID;
    }

    size_t SceneDocument::computeTotalGameObjectCount() const
    {
        size_t count = _listGameObjectNode.size();
        for ( const StreamingCell& cell : _listStreamingCell )
        {
            count += cell._listGameObjectNode.size();
        }
        return count;
    }

    bool SceneDocument::usesDataLayers() const
    {
        const bool bNoObjectInLayer = VectorUtil::allOf( _listGameObjectNode, []( const GameObjectNode& node )
        { return node._listDataLayer.empty(); } );
        const bool bNoCellInLayer   = VectorUtil::allOf( _listStreamingCell, []( const StreamingCell& cell )
        { return cell._listDataLayer.empty(); } );
        return _sceneSettings._listDataLayer.empty() == false || bNoObjectInLayer == false || bNoCellInLayer == false;
    }

    bool SceneDocument::load( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        // 쿠킹본 이름은 쿠커와 같은 규칙 하나다(`AssetCookPath`). 씬 이름(`.scene.xml`)이 아니면 쿠킹본이 없다 — 쿠커가 쿠킹하지 않는다.
        const string binPath = AssetCookPath::toCookedPath( path );

        // 쿠킹본 경로를 직접 받으면 그것을 읽는다. 그 밖은 정책 하나가 고르고, 고른 쪽이 없으면 다른 쪽을 대신 읽지 않는다 — 소스 실행이 옆에 남은
        // 쿠킹본을 읽으면 소스와 어긋난 씬을 모르고 쓴다(`ContentSource`).
        const AssetSuffix* pSuffix = kAssetType.findSuffix( path ); // 쿠킹본인지는 종류의 접미사 표가 정한다(`.scene.bin`)
        if ( pSuffix != nullptr && pSuffix->_role == AssetSuffixRole::Cooked )
            return load( assetID, SerializeFormat::Binary );
        if ( AssetIO::usesSource() )
            return load( assetID, SerializeFormat::XML );
        if ( binPath.empty() == false && load( AssetID{ binPath }, SerializeFormat::Binary ) )
            return true;
        SW_LOG_ERROR_ID( "SceneDocument.CookedContentRequiresCooked", "Cooked content requires the cooked scene: %# (cooked name '%#')", path, binPath );
        return false;
    }

} // namespace sw

#include "SceneDocument.cpp.gen.inl"
